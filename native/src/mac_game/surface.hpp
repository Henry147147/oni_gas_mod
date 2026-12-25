#pragma once
#include "flow_local.hpp"
#include "height_flux.hpp"
namespace ma::experimental::game_kernel {
struct SurfaceResult {
  State state;
  std::vector<Eos> eos;
  std::size_t faces = 0, limited = 0, clusters = 0, largest_cluster = 0;
  // Profile 8: momentum the moved material carried into closed faces
  // (impulse on the fluid) and its operand scale.
  double wall_x = 0, wall_y = 0, wall_ops_x = 0, wall_ops_y = 0;
};
// Conservative anti-diffusive interface correction around the admitted remap.
// Equal phase/remaining-volume parcels retain face J on profiles 2-7 and
// carry their donor face velocities on profile 8; actual G and face-K changes
// are local U work. A bounded local flux limiter admits each correction
// before application. No timestep or whole-world attempt is retried.
// `eos` holds the readings of `initial`; the result returns them, updated
// for every corrected cell.
// Capacity that sharpen reuses across calls; every entry is rewritten
// before it is read.
struct SurfaceScratch {
  std::vector<std::vector<std::pair<std::uint32_t, double>>> cells;
  std::vector<std::vector<std::pair<std::uint64_t, double>>> passives;
  std::vector<Geometry> geom;
  std::vector<double> mass;
  // Frozen phase volumes of the height normals: (identity, volume) slices.
  std::vector<std::size_t> normal_start;
  std::vector<std::pair<std::uint64_t, double>> normal_phases;
  std::vector<std::size_t> parent;
  std::vector<std::uint8_t> registered;
  // A cluster root's place in the cluster list (read only at roots).
  std::vector<std::size_t> cluster_of;
  std::vector<std::vector<std::size_t>> liquid_x, liquid_y;
  // A state the caller no longer needs: its buffers serve the next result.
  State spare;
};
inline SurfaceResult
sharpen(const ma::experimental::MacGrid &source,
        const std::vector<Species> &species, const State &initial,
        std::vector<Eos> eos, double dt, double gravity,
        double detail_fraction = 0,
        ma::experimental::mac_kernel::Pool *executor = nullptr,
        const ma::experimental::mac_kernel::Grid *cached_grid = nullptr,
        SurfaceScratch *reuse = nullptr, bool carry_momentum = false,
        RegionAudit *audit = nullptr, bool normal_sharpening = false) {
  namespace k = ma::experimental::mac_kernel;
  SurfaceResult out;
  bool any = false;
  for (const auto key : initial.masses.species)
    any = any || !species[key].gas;
  if (!any) {
    out.eos = std::move(eos);
    return out;
  }
  k::Grid built;
  if (!cached_grid)
    built = k::Grid(source);
  const auto &g = cached_grid ? *cached_grid : built;
  using Inventory = std::vector<std::pair<std::uint32_t, double>>;
  SurfaceScratch local_scratch;
  auto &scratch = reuse ? *reuse : local_scratch;
  // Fixed row blocks, on the pool when there is one.
  const auto blocks = [&](const std::function<void(std::size_t)> &job) {
    if (executor)
      executor->run(g.blocks, job);
    else
      for (std::size_t block = 0; block < g.blocks; ++block)
        job(block);
  };
  const auto block_cells = [&](std::size_t block) {
    return std::pair{g.block_row_begin(block) * g.W,
                     g.block_row_end(block) * g.W};
  };
  const bool has_passives = !initial.passives.mass.empty();
  auto &cells = scratch.cells;
  auto &passives = scratch.passives;
  auto &geom = scratch.geom;
  auto &mass = scratch.mass;
  cells.resize(g.N);
  passives.resize(g.N);
  geom.resize(g.N);
  mass.resize(g.N);
  auto &parent = scratch.parent;
  parent.resize(g.N);
  // The energies and (profile 8) face momenta the corrections change start
  // as copies of the initial state's, made in the cell pass below into the
  // spare state's buffers when they cover the grid.
  State recycled = std::move(scratch.spare);
  scratch.spare = {};
  const bool whole_rows = initial.energy.size() == g.N && initial.jx.size() == g.NX &&
                          initial.jy.size() == g.NY;
  std::vector<double> energy = std::move(recycled.energy);
  // Profile 8 moves face momentum with the material; otherwise J is read
  // from the initial state and never changes here.
  std::vector<double> carried_x, carried_y;
  if (whole_rows) {
    energy.resize(g.N);
    if (carry_momentum) {
      carried_x = std::move(recycled.jx);
      carried_y = std::move(recycled.jy);
      carried_x.resize(g.NX);
      carried_y.resize(g.NY);
    }
  } else {
    energy = initial.energy;
    if (carry_momentum) {
      carried_x = initial.jx;
      carried_y = initial.jy;
    }
  }
  const auto copy_rows = [&](std::size_t block, const std::vector<double> &from,
                             std::vector<double> &into, bool x) {
    const auto y0 = g.block_row_begin(block);
    const auto first = x ? y0 * g.XW : y0 * g.W,
               end = x ? g.block_row_end(block) * g.XW : g.block_yrow_end(block) * g.W;
    std::copy(from.begin() + static_cast<std::ptrdiff_t>(first),
              from.begin() + static_cast<std::ptrdiff_t>(end),
              into.begin() + static_cast<std::ptrdiff_t>(first));
  };
  const auto &JX = carry_momentum ? carried_x : initial.jx;
  const auto &JY = carry_momentum ? carried_y : initial.jy;
  const auto fluid_face = [&](bool x, std::size_t f) {
    const auto l = (x ? g.xl : g.yl)[f], r = (x ? g.xr : g.yr)[f];
    return l != k::none && r != k::none && !g.wall[l] && !g.wall[r] &&
           !g.closed(!x, f);
  };
  blocks([&](std::size_t block) {
    if (whole_rows) {
      const auto [first, last] = block_cells(block);
      std::copy(initial.energy.begin() + static_cast<std::ptrdiff_t>(first),
                initial.energy.begin() + static_cast<std::ptrdiff_t>(last),
                energy.begin() + static_cast<std::ptrdiff_t>(first));
      if (carry_momentum) {
        copy_rows(block, initial.jx, carried_x, true);
        copy_rows(block, initial.jy, carried_y, false);
      }
    }
    for (auto [i, end] = block_cells(block); i < end; ++i) {
      parent[i] = i;
      cells[i].clear();
      double total = 0;
      for (std::size_t a = initial.masses.offsets[i];
           a < initial.masses.offsets[i + 1]; ++a) {
        cells[i].emplace_back(initial.masses.species[a], initial.masses.mass[a]);
        total += initial.masses.mass[a];
      }
      mass[i] = total;
      passives[i].clear();
      if (has_passives)
        for (std::size_t a = initial.passives.offsets[i];
             a < initial.passives.offsets[i + 1]; ++a)
          passives[i].emplace_back(initial.passives.species[a],
                                   initial.passives.mass[a]);
      if (!g.wall[i])
        geometry_into<true>(geom[i], species, cells[i], energy[i], g.V, gravity,
                      &eos[i]);
      else {
        geom[i].liquid = false;
        geom[i].alpha = 0;
        geom[i].phases.clear();
      }
    }
  });
  // Freeze height normals for the complete correction pass.
  auto &normal_start = scratch.normal_start;
  auto &normal_phases = scratch.normal_phases;
  normal_start.resize(g.N + 1);
  std::vector<std::size_t> block_start(g.blocks + 1);
  blocks([&](std::size_t block) {
    std::size_t count = 0;
    for (auto [i, end] = block_cells(block); i < end; ++i)
      count += geom[i].phases.size();
    block_start[block + 1] = count;
  });
  for (std::size_t block = 0; block < g.blocks; ++block)
    block_start[block + 1] += block_start[block];
  normal_phases.resize(block_start.back());
  blocks([&](std::size_t block) {
    auto at = block_start[block];
    for (auto [i, end] = block_cells(block); i < end; ++i) {
      normal_start[i] = at;
      for (const auto &phase : geom[i].phases)
        normal_phases[at++] = {phase.identity, phase.volume};
    }
  });
  normal_start[g.N] = normal_phases.size();
  const auto phase_volume = [&](std::size_t i, std::uint64_t group) {
    for (const auto &p : geom[i].phases)
      if (p.identity == group)
        return p.volume;
    return 0.;
  };
  // `open_floor`: a solid cell (or the box edge) below the cell is not
  // reflected; it repeats the cell's own fraction instead.
  const auto height_weight = [&](std::size_t i, std::uint64_t group,
                                 bool x_axis, bool open_floor = false) {
    const auto x = static_cast<long>(i % g.W), y = static_cast<long>(i / g.W);
    const auto normal_volume = [&](std::size_t cell) {
      for (auto a = normal_start[cell]; a < normal_start[cell + 1]; ++a)
        if (normal_phases[a].first == group)
          return normal_phases[a].second;
      return 0.;
    };
    const double center = normal_volume(i) / g.V;
    const auto alpha = [&](long cx, long cy) {
      const bool on_floor = open_floor && (gravity >= 0 ? cy < y : cy > y);
      if (on_floor && (cy < 0 || cy >= static_cast<long>(g.H)))
        return center;
      cx = std::clamp(cx, 0L, static_cast<long>(g.W) - 1);
      cy = std::clamp(cy, 0L, static_cast<long>(g.H) - 1);
      const auto j = static_cast<std::size_t>(cx + cy * static_cast<long>(g.W));
      if (!g.wall[j])
        return normal_volume(j) / g.V;
      if (on_floor)
        return center;
      const auto along_y =
                     static_cast<std::size_t>(x + cy * static_cast<long>(g.W)),
                 along_x =
                     static_cast<std::size_t>(cx + y * static_cast<long>(g.W));
      if (!g.wall[along_y])
        return normal_volume(along_y) / g.V;
      if (!g.wall[along_x])
        return normal_volume(along_x) / g.V;
      return center;
    };
    double gx = 0, gy = 0;
    for (long a = -1; a <= 1; ++a) {
      gx += .5 * (alpha(x + 1, y + a) - alpha(x - 1, y + a));
      gy += .5 * (alpha(x + a, y + 1) - alpha(x + a, y - 1));
    }
    if (normal_sharpening) {
      // Match the height remap's dominant-axis slab. Along its tangent,
      // fraction differences describe real surface heights, not interface
      // smearing. Anti-diffusing them gathers water into taller columns and
      // drives cell-scale waves without a resolved gravitational cost.
      if (gx == 0 && gy == 0)
        return 0.;
      return x_axis == (std::abs(gx) > std::abs(gy)) ? 1. : 0.;
    }
    const double scale = std::abs(gx) + std::abs(gy);
    return scale > 0 ? (x_axis ? std::abs(gx) : std::abs(gy)) / scale : .5;
  };
  const double fraction = std::min(.45, 4 * dt);
  struct Receipt {
    std::size_t cell;
    bool x;
    double value;
  };
  struct Counts {
    std::size_t faces = 0, limited = 0;
    std::vector<Receipt> receipts;
  };
  const auto process = [&](bool x_axis, std::size_t face, Counts &counts) {
    const auto &left = x_axis ? g.xl : g.yl, &right = x_axis ? g.xr : g.yr;
    const auto l = left[face], r = right[face];
    if (l == k::none || r == k::none || g.closed(!x_axis, face) ||
        !geom[l].liquid || !geom[r].liquid)
      return;
    std::uint64_t chosen = gas_group;
    std::size_t donor = 0, target = 0;
    double volume = 0;
    // The volume-only geometries are already in identity order. Walk
    // their union once, keeping the original tie break on equal requests.
    const auto &left_phases = geom[l].phases, &right_phases = geom[r].phases;
    const bool multiple =
        left_phases.size() > 1 || right_phases.size() > 1 ||
        left_phases.front().identity != right_phases.front().identity;
    std::size_t ia = 0, ib = 0;
    while (ia < left_phases.size() || ib < right_phases.size()) {
      const auto group = std::min(ia < left_phases.size() ? left_phases[ia].identity : gas_group,
                                  ib < right_phases.size() ? right_phases[ib].identity : gas_group);
      const double vl = ia < left_phases.size() && left_phases[ia].identity == group
                            ? left_phases[ia++].volume : 0.;
      const double vr = ib < right_phases.size() && right_phases[ib].identity == group
                            ? right_phases[ib++].volume : 0.;
      if (vl == vr)
        continue;
      const auto from = vl < vr ? l : r, to = vl < vr ? r : l;
      const double low = std::min(vl, vr), high = std::max(vl, vr),
                   room = g.V - high;
      if (!(low > detail_fraction * g.V && room > detail_fraction * g.V))
        continue;
      const double gradient = std::min(1., (high - low) / (.1 * g.V));
      // Profile 12: between two liquids, a horizontal face is sharpened only
      // where both cells' normals lie along it, reckoned without reflecting
      // the floor. At the edge of a thin water film on the floor under oil
      // the edge cell's normal is horizontal (its own fraction is tiny and
      // the reflected floor repeats the edge step) and the film cell's is
      // vertical; their mean let each liquid gather the film back from its
      // edge every tick, cancelling the flow that spreads it. Gas-liquid
      // faces keep the mean: this rule there lifted the profile-12 boiling
      // control's peak pressure past its bound.
      const double weight = normal_sharpening && x_axis && multiple
          ? std::min(height_weight(l, group, x_axis, true), height_weight(r, group, x_axis, true))
          : .5 * (height_weight(l, group, x_axis) + height_weight(r, group, x_axis));
      const double requested =
          fraction * std::min(low, room) * gradient * weight;
      if (requested > volume) {
        volume = requested;
        chosen = group;
        donor = from;
        target = to;
      }
    }
    if (!(volume > 0) || chosen == gas_group)
      return;
    const double from_volume = phase_volume(donor, chosen),
                 remaining = g.V - phase_volume(target, chosen);
    // The two parcels contain disjoint species: one holds only the chosen
    // phase and the other holds its complement. Keep the delta in key order.
    thread_local Inventory delta;
    delta.clear();
    double forward_energy = 0, back_energy = 0, forward_mass = 0, back_mass = 0;
    for (const auto &[key, value] : cells[donor])
      if (phase_group(species, key) == chosen) {
        const auto &s = species[key];
        const double moved = value * volume / from_volume;
        delta.emplace_back(key, 0. - moved);
        forward_mass += moved;
        forward_energy +=
            moved * (s.offset + s.cv * eos[donor].temperature +
                     (s.gas ? 0
                            : liquid_specific_elastic(s,eos[donor].pressure)));
      }
    for (const auto &[key, value] : cells[target])
      if (phase_group(species, key) != chosen) {
        const auto &s = species[key];
        const double moved = value * volume / remaining;
        delta.emplace_back(key, 0. + moved);
        back_mass += moved;
        back_energy +=
            moved * (s.offset + s.cv * eos[target].temperature +
                     (s.gas ? 0
                            : liquid_specific_elastic(s,eos[target].pressure)));
      }
    std::sort(delta.begin(), delta.end());
    // Anti-diffusion may not reinforce an inverted full-liquid layer.
    // Buoyant exchange remains responsible for its density ordering.
    // Profile 12 refuses every vertical exchange that lifts net mass. The
    // target returns all it holds besides the chosen liquid, which beside a
    // second liquid is not the phase across this interface: oil drawn up
    // from a water/oil cell into the oil above trades for that cell's gas,
    // and oil drawn down from an oil/gas cell trades for the water below.
    // The first holds a tilted liquid-liquid interface off level; the second
    // mixes a resting oil layer whose top lies inside a cell. Under a resting
    // gas-liquid surface the fuller cell is the lower one, so liquid moves
    // down and this refuses nothing there.
    if (!x_axis &&
        (normal_sharpening ||
         (geom[donor].alpha > .99 && geom[target].alpha > .99)) &&
        gravity * (double(target / g.W) - double(donor / g.W)) *
                (forward_mass - back_mass) >
            0)
      return;
    thread_local std::vector<std::pair<bool, std::size_t>> faces;
    faces.clear();
    for (const auto i : {donor, target})
      for (const auto &entry :
           {std::pair{true, g.left_face(i)}, std::pair{true, g.right_face(i)},
            std::pair{false, g.bottom_face(i)},
            std::pair{false, g.top_face(i)}})
        faces.push_back(entry);
    std::sort(faces.begin(), faces.end());
    faces.erase(std::unique(faces.begin(), faces.end()), faces.end());
    thread_local std::vector<std::size_t> touched;
    touched.assign({donor, target});
    for (const auto &[x, f] : faces)
      if (carry_momentum || (x ? JX : JY)[f] != 0)
        for (const auto i : {(x ? g.xl : g.yl)[f], (x ? g.xr : g.yr)[f]})
          if (i != k::none && !g.wall[i])
            touched.push_back(i);
    std::sort(touched.begin(), touched.end());
    touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
    struct Local {
      std::size_t i = 0;
      Inventory inventory;
      double energy = 0, mass = 0;
      Eos eos;
      bool changed = true;
    };
    // Profile 8: the momentum the trial leaves on `faces`, and what moved
    // material carried into closed faces.
    struct Trial {
      std::vector<Local> rows;
      std::vector<double> momentum;
      std::vector<Receipt> walls;
    };
    // A rejected limiter probe must leave the last successful trial
    // intact. Recycle both sets of inventories between faces on this worker.
    thread_local Trial first, second;
    const auto trial = [&](double theta, Trial &result) {
      auto &local = result.rows;
      local.resize(touched.size());
      result.walls.clear();
      std::size_t nrow = 0;
      for (const auto i : touched) {
        auto &row = local[nrow++];
        row.inventory.clear();
        row.i = i;
        row.energy = energy[i];
        row.mass = mass[i];
        if (i == donor || i == target) {
          // Both inventories are ordered by species. Merge them in that
          // same order on every limiter trial, including delta-only species.
          const auto &base = cells[i];
          row.inventory.reserve(base.size() + delta.size());
          auto held = base.begin();
          auto change = delta.cbegin();
          row.mass = 0;
          while (held != base.end() || change != delta.cend()) {
            const auto key = held == base.end() ? change->first :
                change == delta.cend() ? held->first : std::min(held->first, change->first);
            double value = 0;
            if (held != base.end() && held->first == key) value = (held++)->second;
            if (change != delta.cend() && change->first == key)
              value += (i == donor ? 1 : -1) * theta * (change++)->second;
            if (value < 0 || !std::isfinite(value))
              return false;
            if (value > 0) {
              row.inventory.emplace_back(key, value);
              row.mass += value;
            }
          }
          row.energy +=
              (i == donor ? 1 : -1) * theta * (back_energy - forward_energy);
        }
      }
      const auto find = [&](std::size_t i) -> Local & {
        for (auto &row : local)
          if (row.i == i)
            return row;
        throw std::runtime_error("Private surface local footprint incomplete");
      };
      DoubleDouble potential;
      for (const auto i : {donor, target}) {
        const double h = (static_cast<double>(i / g.W) + .5) * source.spacing_m;
        potential.add(mass[i] * gravity * h);
        potential.add(-find(i).mass * gravity * h);
      }
      find(donor).energy += .5 * potential.value();
      find(target).energy += .5 * potential.value();
      const auto m = [&](k::Index i, bool updated) {
        if (i == k::none || g.wall[i])
          return 0.;
        return updated ? find(i).mass : mass[i];
      };
      if (!carry_momentum)
        for (const auto &[x, f] : faces) {
          const auto a = (x ? g.xl : g.yl)[f], b = (x ? g.xr : g.yr)[f];
          const double j = (x ? initial.jx : initial.jy)[f];
          if (j == 0)
            continue;
          const double I0 = .5 * (m(a, false) + m(b, false)),
                       I1 = .5 * (m(a, true) + m(b, true));
          if (!(I0 > 0 && I1 > 0))
            return false;
          const double heat = .5 * j * (j / I0) - .5 * j * (j / I1),
                       sum = m(a, true) + m(b, true);
          if (a != k::none && !g.wall[a])
            find(a).energy += heat * m(a, true) / sum;
          if (b != k::none && !g.wall[b])
            find(b).energy += heat * m(b, true) / sum;
        }
      else {
        // Each parcel keeps the velocities of the faces it leaves: the
        // forward parcel's half on each donor face moves to the target's
        // face on the same side, the backward parcel's likewise. Momentum
        // reaching a closed face is a wall impulse; every face's kinetic
        // energy change is local heat.
        auto &next = result.momentum;
        next.resize(faces.size());
        for (std::size_t n = 0; n < faces.size(); ++n)
          next[n] = (faces[n].first ? JX : JY)[faces[n].second];
        const auto position = [&](std::pair<bool, std::size_t> which_face) {
          return static_cast<std::size_t>(
              std::lower_bound(faces.begin(), faces.end(), which_face) - faces.begin());
        };
        const auto side = [&](std::size_t cell, unsigned which) {
          return which == 0   ? std::pair{true, g.left_face(cell)}
                 : which == 1 ? std::pair{true, g.right_face(cell)}
                 : which == 2 ? std::pair{false, g.bottom_face(cell)}
                              : std::pair{false, g.top_face(cell)};
        };
        bool valid = true;
        const auto velocity = [&](std::pair<bool, std::size_t> which_face) {
          const double j = (which_face.first ? JX : JY)[which_face.second];
          if (j == 0)
            return 0.;
          const auto a = (which_face.first ? g.xl : g.yl)[which_face.second],
                     b = (which_face.first ? g.xr : g.yr)[which_face.second];
          const double I0 = .5 * (m(a, false) + m(b, false));
          if (!(I0 > 0))
            valid = false;
          return I0 > 0 ? j / I0 : 0.;
        };
        const auto carry = [&](std::pair<bool, std::size_t> from,
                               std::pair<bool, std::size_t> to,
                               std::size_t receiver, double amount) {
          if (amount == 0)
            return;
          next[position(from)] -= amount;
          if (fluid_face(to.first, to.second))
            next[position(to)] += amount;
          else
            result.walls.push_back({receiver, to.first, -amount});
        };
        const double moved_forward = theta * forward_mass,
                     moved_back = theta * back_mass;
        for (unsigned which = 0; which < 4; ++which) {
          const auto d = side(donor, which), t = side(target, which);
          const double forward = .5 * moved_forward * velocity(d),
                       backward = .5 * moved_back * velocity(t);
          carry(d, t, target, forward);
          carry(t, d, donor, backward);
        }
        if (!valid)
          return false;
        for (std::size_t n = 0; n < faces.size(); ++n) {
          const auto [x, f] = faces[n];
          const double j0 = (x ? JX : JY)[f], j1 = next[n];
          if (j0 == 0 && j1 == 0)
            continue;
          const auto a = (x ? g.xl : g.yl)[f], b = (x ? g.xr : g.yr)[f];
          const double I0 = .5 * (m(a, false) + m(b, false)),
                       I1 = .5 * (m(a, true) + m(b, true));
          if ((j0 != 0 && !(I0 > 0)) || !(I1 > 0))
            return false;
          const double heat = (j0 == 0 ? 0. : .5 * j0 * (j0 / I0)) -
                              (j1 == 0 ? 0. : .5 * j1 * (j1 / I1)),
                       sum = m(a, true) + m(b, true);
          if (a != k::none && !g.wall[a])
            find(a).energy += heat * m(a, true) / sum;
          if (b != k::none && !g.wall[b])
            find(b).energy += heat * m(b, true) / sum;
        }
      }
      try {
        for (auto &row : local) {
          // A neighbouring cell only exchanges kinetic heat. If its energy
          // bits are unchanged, both its reading and geometry are current.
          row.changed = row.i == donor || row.i == target ||
              std::bit_cast<std::uint64_t>(row.energy) != std::bit_cast<std::uint64_t>(energy[row.i]);
          if (!row.changed) continue;
          const auto &inventory =
              row.i == donor || row.i == target ? row.inventory : cells[row.i];
          row.eos = evaluate_selected(
              species, inventory.size(),
              [&](std::size_t a) { return inventory[a].first; },
              [&](std::size_t a) { return inventory[a].second; }, row.energy,
              g.V);
        }
      } catch (const std::runtime_error &) {
        return false;
      }
      return true;
    };
    double accepted = 1;
    Trial *candidate = trial(1, first) ? &first : nullptr;
    if (!candidate) {
      ++counts.limited;
      double low = 0, high = 1;
      for (unsigned iteration = 0; iteration < 12; ++iteration) {
        const double middle = .5 * (low + high);
        Trial &probe = candidate == &first ? second : first;
        if (trial(middle, probe)) {
          low = middle;
          candidate = &probe;
        } else
          high = middle;
      }
      accepted = low;
    }
    if (!candidate || accepted == 0)
      return;
    // A plain passive moves with the mass share. A carried one (profile 12)
    // moves with its carrier's share: the donor gives liquid of the chosen
    // group, the target returns its gas and other liquids. A carrier the
    // cell does not hold leaves its passives to the phase it does hold.
    std::map<std::uint64_t, double> passive_delta;
    if (!passives[donor].empty() || !passives[target].empty()) {
      const auto held = [&](std::size_t i) {
        std::pair<double, double> sum{};
        for (const auto &[key, value] : cells[i])
          (species[key].gas ? sum.first : sum.second) += value;
        return sum;
      };
      const auto [donor_gas, donor_liquid] = held(donor);
      const auto [target_gas, target_liquid] = held(target);
      double back_gas = 0, back_liquid = 0;
      for (const auto &[key, value] : cells[target])
        if (phase_group(species, key) != chosen)
          (species[key].gas ? back_gas : back_liquid) +=
              value * volume / remaining;
      const auto liquid_carried = [](std::uint64_t identity, double gas,
                                     double liquid) {
        return identity & ma::passive_liquid_carrier ? liquid > 0 : !(gas > 0);
      };
      for (const auto &[identity, quantity] : passives[donor]) {
        const double share =
            !(identity & ma::passive_carrier_mask) ? forward_mass / mass[donor]
            : liquid_carried(identity, donor_gas, donor_liquid)
                ? forward_mass / donor_liquid
                : 0;
        if (share > 0)
          passive_delta[identity] -= quantity * (accepted * share);
      }
      for (const auto &[identity, quantity] : passives[target]) {
        const double share =
            !(identity & ma::passive_carrier_mask) ? back_mass / mass[target]
            : liquid_carried(identity, target_gas, target_liquid)
                ? (target_liquid > 0 ? back_liquid / target_liquid : 0)
                : back_gas / target_gas;
        if (share > 0)
          passive_delta[identity] += quantity * (accepted * share);
      }
    }
    for (const auto i : {donor, target}) {
      if (passives[i].empty() && passive_delta.empty()) continue;
      std::map<std::uint64_t, double> inventory;
      for (const auto &[identity, quantity] : passives[i])
        inventory[identity] = quantity;
      for (const auto &[identity, quantity] : passive_delta)
        inventory[identity] += (i == donor ? 1 : -1) * quantity;
      passives[i].clear();
      for (const auto &[identity, quantity] : inventory) {
        if (quantity < 0)
          throw std::runtime_error("Private surface passive budget failed");
        if (quantity > 0)
          passives[i].emplace_back(identity, quantity);
      }
    }
    if (carry_momentum) {
      for (std::size_t n = 0; n < faces.size(); ++n)
        (faces[n].first ? carried_x : carried_y)[faces[n].second] =
            candidate->momentum[n];
      counts.receipts.insert(counts.receipts.end(), candidate->walls.begin(),
                             candidate->walls.end());
    }
    for (auto &row : candidate->rows) {
      if (!row.changed) continue;
      if (row.i == donor || row.i == target)
        cells[row.i].swap(row.inventory);
      mass[row.i] = row.mass;
      energy[row.i] = row.energy;
      eos[row.i] = row.eos;
      geometry_into<true>(geom[row.i], species, cells[row.i], energy[row.i], g.V,
                    gravity, &row.eos);
    }
    ++counts.faces;
  };
  // Disjoint correction footprints commute. Preserve the original x/y
  // face order inside each connected footprint cluster, and run only
  // independent clusters concurrently.
  struct Action {
    bool x;
    std::size_t face;
  };
  std::vector<Action> actions;
  const auto root = [&](std::size_t i) {
    while (parent[i] != i) {
      parent[i] = parent[parent[i]];
      i = parent[i];
    }
    return i;
  };
  // A cluster's root is its lowest cell, whatever the union order.
  const auto unite = [&](std::size_t a, std::size_t b) {
    a = root(a);
    b = root(b);
    if (a != b)
      parent[std::max(a, b)] = std::min(a, b);
  };
  const auto liquid_face = [&](bool x, std::size_t f) {
    const auto l = (x ? g.xl : g.yl)[f], r = (x ? g.xr : g.yr)[f];
    return l != k::none && r != k::none && !g.closed(!x, f) &&
           geom[l].liquid && geom[r].liquid;
  };
  // Every correction involving a cell touches the same neighbours.
  // Union that footprint once per endpoint, even when all four faces
  // participate. Both endpoints of each action still share one cluster.
  auto &registered = scratch.registered;
  registered.assign(g.N, 0);
  const auto register_cell = [&](std::size_t i) {
    if (registered[i]) return;
    registered[i] = 1;
    const auto neighbour = [&](k::Index cell, bool x, std::size_t f) {
      if (cell != k::none && !g.wall[cell] &&
          (carry_momentum || (x ? initial.jx : initial.jy)[f] != 0))
        unite(i, cell);
    };
    neighbour(g.xl[g.left_face(i)], true, g.left_face(i));
    neighbour(g.xr[g.right_face(i)], true, g.right_face(i));
    neighbour(g.yl[g.bottom_face(i)], false, g.bottom_face(i));
    neighbour(g.yr[g.top_face(i)], false, g.top_face(i));
  };
  const auto register_face = [&](bool x, std::size_t f) {
    const auto l = (x ? g.xl : g.yl)[f], r = (x ? g.xr : g.yr)[f];
    actions.push_back({x, f});
    unite(l, r);
    register_cell(l);
    register_cell(r);
  };
  // Liquid/liquid faces are found in row blocks, then registered in face
  // order: x faces, then y faces.
  auto &liquid_x = scratch.liquid_x, &liquid_y = scratch.liquid_y;
  liquid_x.resize(g.blocks);
  liquid_y.resize(g.blocks);
  blocks([&](std::size_t block) {
    liquid_x[block].clear();
    liquid_y[block].clear();
    const auto y0 = g.block_row_begin(block);
    for (std::size_t f = y0 * g.XW; f < g.block_row_end(block) * g.XW; ++f)
      if (liquid_face(true, f))
        liquid_x[block].push_back(f);
    for (std::size_t f = y0 * g.W; f < g.block_yrow_end(block) * g.W; ++f)
      if (liquid_face(false, f))
        liquid_y[block].push_back(f);
  });
  for (const auto &list : liquid_x)
    for (const auto f : list)
      register_face(true, f);
  for (const auto &list : liquid_y)
    for (const auto f : list)
      register_face(false, f);
  // Clusters in order of their root (lowest) cell, each with its actions
  // in registration order.
  std::vector<std::size_t> roots;
  for (const auto action : actions) {
    const auto at = root((action.x ? g.xl : g.yl)[action.face]);
    if (roots.empty() || roots.back() != at)
      roots.push_back(at);
  }
  std::sort(roots.begin(), roots.end());
  roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
  auto &cluster_of = scratch.cluster_of;
  cluster_of.resize(g.N);
  for (std::size_t c = 0; c < roots.size(); ++c)
    cluster_of[roots[c]] = c;
  std::vector<std::vector<Action>> clusters(roots.size());
  for (const auto action : actions)
    clusters[cluster_of[root((action.x ? g.xl : g.yl)[action.face])]].push_back(action);
  for (const auto &list : clusters)
    out.largest_cluster = std::max(out.largest_cluster, list.size());
  out.clusters = clusters.size();
  std::vector<Counts> counts(clusters.size());
  std::vector<std::exception_ptr> errors(clusters.size());
  const auto execute = [&](std::size_t index) {
    try {
      for (const auto action : clusters[index])
        process(action.x, action.face, counts[index]);
    } catch (...) {
      errors[index] = std::current_exception();
    }
  };
  if (executor)
    executor->run(clusters.size(), execute);
  else
    for (std::size_t index = 0; index < clusters.size(); ++index)
      execute(index);
  for (std::size_t index = 0; index < clusters.size(); ++index) {
    if (errors[index])
      std::rethrow_exception(errors[index]);
    out.faces += counts[index].faces;
    out.limited += counts[index].limited;
  }
  if (out.faces == 0) {
    // Nothing moved: the buffers serve the next call.
    recycled.energy = std::move(energy);
    if (carry_momentum) {
      recycled.jx = std::move(carried_x);
      recycled.jy = std::move(carried_y);
    }
    scratch.spare = std::move(recycled);
    out.eos = std::move(eos);
    return out;
  }
  // Wall impulses of carried momentum, booked in cluster order.
  DoubleDouble wall_x, wall_y, ops_x, ops_y;
  for (const auto &cluster : counts)
    for (const auto &receipt : cluster.receipts) {
      (receipt.x ? wall_x : wall_y).add(receipt.value);
      (receipt.x ? ops_x : ops_y).add(std::abs(receipt.value));
      if (audit)
        audit->momentum_receipt(receipt.cell, receipt.x, receipt.value,
                                std::abs(receipt.value));
    }
  out.wall_x = wall_x.value();
  out.wall_y = wall_y.value();
  out.wall_ops_x = ops_x.value();
  out.wall_ops_y = ops_y.value();
  out.state.energy = std::move(energy);
  if (carry_momentum) {
    out.state.jx = std::move(carried_x);
    out.state.jy = std::move(carried_y);
  } else if (whole_rows) {
    out.state.jx = std::move(recycled.jx);
    out.state.jy = std::move(recycled.jy);
    out.state.jx.resize(g.NX);
    out.state.jy.resize(g.NY);
    blocks([&](std::size_t block) {
      copy_rows(block, initial.jx, out.state.jx, true);
      copy_rows(block, initial.jy, out.state.jy, false);
    });
  } else {
    out.state.jx = initial.jx;
    out.state.jy = initial.jy;
  }
  out.state.masses = std::move(recycled.masses);
  if (has_passives)
    out.state.passives = std::move(recycled.passives);
  // Corrected inventories back to sparse form, from per-block counts.
  const auto pack = [&](const auto &rows, auto &into) {
    std::vector<std::size_t> start(g.blocks + 1);
    blocks([&](std::size_t block) {
      std::size_t count = 0;
      for (auto [i, end] = block_cells(block); i < end; ++i)
        count += rows[i].size();
      start[block + 1] = count;
    });
    for (std::size_t block = 0; block < g.blocks; ++block)
      start[block + 1] += start[block];
    into.offsets.resize(g.N + 1);
    into.species.resize(start.back());
    into.mass.resize(start.back());
    into.offsets[0] = 0;
    blocks([&](std::size_t block) {
      auto at = start[block];
      for (auto [i, end] = block_cells(block); i < end; ++i) {
        for (const auto &[key, value] : rows[i]) {
          into.species[at] = key;
          into.mass[at] = value;
          ++at;
        }
        into.offsets[i + 1] = at;
      }
    });
  };
  pack(cells, out.state.masses);
  if (has_passives)
    pack(passives, out.state.passives);
  out.eos = std::move(eos);
  return out;
}
} // namespace ma::experimental::game_kernel
