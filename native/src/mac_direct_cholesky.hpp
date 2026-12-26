#pragma once
// Sparse Cholesky of a game pressure system (MAC_GAME_KERNEL.md, "Large
// pressure and heat components"): geometric nested dissection on the cell
// grid orders the unknowns, Liu's elimination tree and the rows' subtrees
// give the factor's pattern, and an up-looking factorisation fills it.
// Written for this solver from the textbook algorithms. Independent
// subtrees may run concurrently. The arithmetic order in each row is fixed.
// Tested by ma_mac_direct_cholesky_tests against a dense factorisation.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace ma::experimental::mac_kernel::direct {
inline constexpr auto absent = ~std::size_t{0};
// Symmetric graph without self loops, CSR, with the order of its nodes.
struct Graph {
    std::vector<std::size_t> offsets, columns;
    std::vector<std::array<std::size_t, 2>> at; // grid coordinates (x, y)
    [[nodiscard]] std::size_t size() const { return at.size(); }
};
// Orders the nodes: recursively, the grid line (row or column) with the
// fewest nodes that leaves at least a fifth on either side separates the
// rest, which is ordered first. A part of at most `leaf` nodes keeps its
// given order.
inline std::vector<std::size_t> nested_dissection(const Graph& g, std::size_t leaf = 48) {
    std::vector<std::size_t> order(g.size()), all(g.size()), count;
    for (std::size_t i = 0; i < all.size(); ++i) all[i] = i;
    const auto split = [&](const auto& self, std::span<std::size_t> cells, std::span<std::size_t> out, bool to_out) -> void {
        if (cells.size() <= leaf) { if (to_out) std::copy(cells.begin(), cells.end(), out.begin()); return; }
        std::array<std::size_t, 2> lo = g.at[cells[0]], hi = lo;
        for (const auto c : cells)
            for (std::size_t a = 0; a < 2; ++a) { lo[a] = std::min(lo[a], g.at[c][a]); hi[a] = std::max(hi[a], g.at[c][a]); }
        std::size_t best_axis = 2, best_line = 0, left = 0, right = 0;
        double best = 0;
        for (std::size_t a = 0; a < 2; ++a) {
            const auto extent = hi[a] - lo[a] + 1;
            if (extent < 3) continue;
            count.assign(extent, 0);
            for (const auto c : cells) ++count[g.at[c][a] - lo[a]];
            std::size_t below = count[0];
            const auto total = cells.size();
            for (std::size_t k = 1; k + 1 < extent; below += count[k], ++k) {
                const auto above = total - below - count[k];
                if (5 * below < total || 5 * above < total) continue;
                const double imbalance = std::abs(static_cast<double>(below) - static_cast<double>(above)) / static_cast<double>(total);
                const double score = static_cast<double>(count[k]) * (1 + imbalance);
                if (best_axis == 2 || score < best) {
                    best = score; left = below; right = above;
                    best_axis = a; best_line = lo[a] + k;
                }
            }
        }
        if (best_axis == 2) { if (to_out) std::copy(cells.begin(), cells.end(), out.begin()); return; }
        // The winning histogram gives all three lengths. Partition
        // stably into the other buffer so ties keep the original order.
        std::size_t i = 0, j = left, k = left + right;
        for (const auto c : cells) {
            const auto v = g.at[c][best_axis];
            out[v < best_line ? i++ : v > best_line ? j++ : k++] = c;
        }
        self(self, out.first(left), cells.first(left), !to_out);
        self(self, out.subspan(left, right), cells.subspan(left, right), !to_out);
        if (!to_out) {
            const auto separator = out.subspan(left + right);
            std::copy(separator.begin(), separator.end(), cells.subspan(left + right).begin());
        }
    };
    split(split, all, order, true);
    return order;
}
// The pattern of the factor of the permuted system.
struct Symbolic {
    std::size_t n = 0;
    std::vector<std::size_t> perm, parent; // perm[new] = old; elimination tree
    std::vector<std::size_t> Lp;                     // column starts; diagonal first
    // For each permuted row, just the earlier neighbours in face order.
    // The source indexes the original weights, which change every solve.
    struct Entry { std::size_t column, source; };
    std::vector<std::size_t> upper_offsets;
    std::vector<Entry> upper;
    double flops = 0;                                // sum of squared column counts: the factor's work
};
template<class Neighbours>
inline Symbolic analyse_rows(std::vector<std::size_t> perm, const Neighbours& neighbours) {
    Symbolic s;
    s.n = perm.size(); s.perm = std::move(perm);
    std::vector<std::size_t> inverse(s.n);
    for (std::size_t k = 0; k < s.n; ++k) inverse[s.perm[k]] = k;
    s.upper_offsets.assign(s.n + 1, 0);
    s.upper.reserve(2 * s.n);
    for (std::size_t k = 0; k < s.n; ++k) {
        neighbours(s.perm[k], [&](std::size_t old, std::size_t source) {
            if (inverse[old] < k) s.upper.push_back({inverse[old], source});
        });
        s.upper_offsets[k + 1] = s.upper.size();
    }
    s.parent.assign(s.n, absent);
    std::vector<std::size_t> ancestor(s.n, absent);
    for (std::size_t k = 0; k < s.n; ++k)
        for (auto q = s.upper_offsets[k]; q < s.upper_offsets[k + 1]; ++q)
            for (auto i = s.upper[q].column; i != absent && i < k;) {
                const auto next = ancestor[i];
                ancestor[i] = k;
                if (next == absent) { s.parent[i] = k; break; }
                i = next;
            }
    std::vector<std::size_t> counts(s.n, 1), mark(s.n, absent);
    for (std::size_t k = 0; k < s.n; ++k) {
        mark[k] = k;
        for (auto q = s.upper_offsets[k]; q < s.upper_offsets[k + 1]; ++q)
            for (auto i = s.upper[q].column; mark[i] != k; i = s.parent[i]) { ++counts[i]; mark[i] = k; }
    }
    s.Lp.assign(s.n + 1, 0);
    for (std::size_t j = 0; j < s.n; ++j) {
        s.Lp[j + 1] = s.Lp[j] + counts[j];
        s.flops += static_cast<double>(counts[j]) * static_cast<double>(counts[j]);
    }
    return s;
}
inline Symbolic analyse(const Graph& g, std::vector<std::size_t> perm) {
    return analyse_rows(std::move(perm), [&](std::size_t old, const auto& add) {
        for (auto p = g.offsets[old]; p < g.offsets[old + 1]; ++p) add(g.columns[p], p);
    });
}
// Jobs hold whole elimination subtrees in increasing row order.
// Job zero is the serial tail. No independent job of at most limit
// rows can include a node with more than limit rows in its subtree.
// All other nodes fit: take the maximal subtrees below that bound.
struct Schedule {
    std::vector<std::size_t> order, offsets;
};
inline Schedule schedule(const Symbolic& s, std::size_t limit) {
    std::vector<std::size_t> job(s.n, 1);
    for (std::size_t i = 0; i < s.n; ++i)
        if (s.parent[i] != absent) job[s.parent[i]] += job[i];
    // Replace the subtree counts by job indices, parents first. Pack
    // small independent trees together until the next would overflow.
    Schedule plan;
    auto& offsets = plan.offsets;
    offsets.push_back(0);
    for (auto i = s.n; i-- > 0;) {
        const auto count = job[i];
        if (count > limit) { job[i] = 0; ++offsets[0]; }
        else if (s.parent[i] != absent && job[s.parent[i]]) job[i] = job[s.parent[i]];
        else {
            if (offsets.size() == 1 || offsets.back() + count > limit) offsets.push_back(0);
            offsets.back() += count;
            job[i] = offsets.size() - 1;
        }
    }
    for (std::size_t i = 1; i < offsets.size(); ++i) offsets[i] += offsets[i - 1];
    plan.order.resize(s.n);
    for (auto i = s.n; i-- > 0;) plan.order[--offsets[job[i]]] = i;
    offsets.push_back(s.n);
    return plan;
}
struct Factor {
    std::vector<double> Lx, x;
    std::vector<std::size_t> local; // length of each column before the serial tail
    // A kernel grid has at most a million cells. Column starts remain
    // size_t because the number of filled entries can be much larger.
    std::vector<std::uint32_t> Li;
    std::vector<std::size_t> stack, mark, fill;
};
// diagonal[old], weight(source) = A(old row, old column) off the diagonal.
// False on a pivot that is not positive and finite.
template<class Weight, class Pool>
inline bool factor_rows(const Symbolic& s, const std::vector<double>& diagonal, const Weight& weight,
    Factor& f, Pool& pool, const Schedule* plan) {
    if (s.n > UINT32_MAX) return false;
    // The diagonal starts each column with fill=1. Updates only read
    // its written prefix, even when a previous factor failed at a pivot.
    f.Lx.resize(s.Lp.back()); f.Li.resize(s.Lp.back());
    f.x.assign(s.n, 0); f.mark.assign(s.n, absent); f.fill.resize(s.n); f.stack.resize(s.n);
    const auto row = [&](std::size_t k, std::size_t begin, std::size_t end) {
        auto top = end;
        f.mark[k] = k;
        double pivot = diagonal[s.perm[k]];
        for (auto q = s.upper_offsets[k]; q < s.upper_offsets[k + 1]; ++q) {
            const auto i = s.upper[q].column;
            f.x[i] += weight(s.upper[q].source);
            std::size_t length = begin;
            for (auto j = i; f.mark[j] != k; j = s.parent[j]) { f.stack[length++] = j; f.mark[j] = k; }
            while (length > begin) f.stack[--top] = f.stack[--length];
        }
        for (; top < end; ++top) {
            const auto i = f.stack[top];
            // In the filled graph the later neighbours of i are a
            // clique. Its first neighbour j therefore has every later
            // row of i. Equal prefix lengths (after dropping j from
            // i) mean the two written tails have identical row indices.
            // Visit each destination once, in the original update order.
            if (top + 1 < end && s.parent[i] == f.stack[top + 1]) {
                const auto j = f.stack[top + 1];
                if (f.fill[i] == f.fill[j] + 1) {
                    const auto a = s.Lp[i], b = s.Lp[j];
                    const double first = f.x[i] / f.Lx[a];
                    const double second = (f.x[j] - f.Lx[a + 1] * first) / f.Lx[b];
                    f.x[i] = f.x[j] = 0;
                    const auto at = a + f.fill[i]++, next = b + f.fill[j]++;
                    for (auto u = a + 2, v = b + 1; u < at; ++u, ++v) {
                        auto& x = f.x[f.Li[u]];
                        x -= f.Lx[u] * first;
                        x -= f.Lx[v] * second;
                    }
                    pivot -= first * first;
                    pivot -= second * second;
                    f.Li[at] = f.Li[next] = static_cast<std::uint32_t>(k);
                    f.Lx[at] = first;
                    f.Lx[next] = second;
                    ++top;
                    continue;
                }
            }
            const double value = f.x[i] / f.Lx[s.Lp[i]];
            f.x[i] = 0;
            for (auto p = s.Lp[i] + 1; p < s.Lp[i] + f.fill[i]; ++p) f.x[f.Li[p]] -= f.Lx[p] * value;
            pivot -= value * value;
            const auto at = s.Lp[i] + f.fill[i]++;
            f.Li[at] = static_cast<std::uint32_t>(k); f.Lx[at] = value;
        }
        if (!(pivot > 0) || !std::isfinite(pivot)) return false;
        f.Li[s.Lp[k]] = static_cast<std::uint32_t>(k); f.Lx[s.Lp[k]] = std::sqrt(pivot); f.fill[k] = 1;
        return true;
    };
    if (!plan) {
        for (std::size_t k = 0; k < s.n; ++k) if (!row(k, 0, s.n)) return false;
        return true;
    }
    // A row accesses only its descendants and itself. Each job gets
    // a disjoint stack slice large enough for its entire reach. Entries
    // of any column belong to one ancestor chain and are appended in
    // exactly the same row order as in serial factorization.
    const auto& offsets = plan->offsets;
    const auto& order = plan->order;
    f.local.assign(s.n, 0);
    const auto jobs = offsets.size() - 2;
    std::vector<unsigned char> failed(jobs);
    pool.run(jobs, [&](std::size_t job) {
        const auto begin = offsets[job + 1], end = offsets[job + 2];
        for (auto k = begin; k < end; ++k)
            if (!row(order[k], begin, end)) { failed[job] = 1; return; }
        // Save each column's local prefix before the tail appends to it.
        for (auto k = begin; k < end; ++k) f.local[order[k]] = f.fill[order[k]];
    });
    if (std::find(failed.begin(), failed.end(), 1) != failed.end()) return false;
    for (std::size_t k = 0; k < offsets[1]; ++k) if (!row(order[k], 0, s.n)) return false;
    return true;
}
// out[old] = A^-1 b[old]; `work` is scratch.
template<class Pool>
inline void solve(const Symbolic& s, const Factor& f, const std::vector<double>& b,
    std::vector<double>& out, std::vector<double>& work, Pool& pool, const Schedule* plan) {
    work.resize(s.n);

    if (plan) {
        for (std::size_t k = 0; k < plan->offsets[1]; ++k) {
            const auto j = plan->order[k];
            work[j] = b[s.perm[j]];
        }
        // Forward substitution sends values to later rows. Process only
        // each subtree's private destinations in parallel, then scatter
        // the remaining contributions to the tail in column order.
        pool.run(plan->offsets.size() - 2, [&](std::size_t job) {
            for (auto k = plan->offsets[job + 1]; k < plan->offsets[job + 2]; ++k) {
                const auto j = plan->order[k];
                work[j] = b[s.perm[j]];
            }
            for (auto k = plan->offsets[job + 1]; k < plan->offsets[job + 2]; ++k) {
                const auto j = plan->order[k];
                work[j] /= f.Lx[s.Lp[j]];
                for (auto p = s.Lp[j] + 1; p < s.Lp[j] + f.local[j]; ++p)
                    work[f.Li[p]] -= f.Lx[p] * work[j];
            }
        });
        for (std::size_t j = 0; j < s.n; ++j) {
            auto next = f.local[j];
            if (!next) { work[j] /= f.Lx[s.Lp[j]]; next = 1; }
            for (auto p = s.Lp[j] + next; p < s.Lp[j + 1]; ++p) work[f.Li[p]] -= f.Lx[p] * work[j];
        }
    } else {
        for (std::size_t k = 0; k < s.n; ++k) work[k] = b[s.perm[k]];
        for (std::size_t j = 0; j < s.n; ++j) {
            work[j] /= f.Lx[s.Lp[j]];
            for (auto p = s.Lp[j] + 1; p < s.Lp[j + 1]; ++p) work[f.Li[p]] -= f.Lx[p] * work[j];
        }
    }
    out.resize(s.n);
    const auto backward = [&](std::size_t j) {
        double value = work[j];
        for (auto p = s.Lp[j] + 1; p < s.Lp[j + 1]; ++p) value -= f.Lx[p] * work[f.Li[p]];
        out[s.perm[j]] = work[j] = value / f.Lx[s.Lp[j]];
    };
    if (plan) {
        // In reverse, solve the common ancestors before their subtrees.
        for (auto k = plan->offsets[1]; k-- > 0;) backward(plan->order[k]);
        pool.run(plan->offsets.size() - 2, [&](std::size_t job) {
            for (auto k = plan->offsets[job + 2]; k-- > plan->offsets[job + 1];) backward(plan->order[k]);
        });
    } else for (auto j = s.n; j-- > 0;) backward(j);

}

// Standalone CSR interface used by the dense-reference checks.
struct Serial {
    void run(std::size_t count, const auto& job) const {
        for (std::size_t i = 0; i < count; ++i) job(i);
    }
};
inline bool factor(const Symbolic& s, const Graph&, const std::vector<double>& diagonal, const std::vector<double>& off, Factor& f) {
    Serial serial;
    return factor_rows(s, diagonal, [&](std::size_t source) { return off[source]; }, f, serial, nullptr);
}
inline void solve(const Symbolic& s, const Factor& f, const std::vector<double>& b, std::vector<double>& out, std::vector<double>& work) {
    Serial serial;
    solve(s, f, b, out, work, serial, nullptr);
}
}
