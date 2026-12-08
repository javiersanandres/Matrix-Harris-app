#include "HorizontalOrder.h"
#include "HorizontalOrderBackendTestHook.h"
#include "HorizontalOrderMIP.h"
#include "MipBackend.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <limits>
#include <memory>
#include <numeric>
#include <queue>
#include <random>
#include <vector>


// ==============================================================================================
// The vertical order of the horizontal bars in each layer gap, minimising their crossings.
//
// With the nodes' x fixed, every pair of bars has a known number of crossings in each of its two
// orders (BarCosts), so the problem is the linear ordering problem: find the order of the bars
// that minimises the sum, over the pairs, of the cost of the order each pair is in. Seen as a
// graph, it is the minimum-weight feedback arc set of the PREFERENCE GRAPH, which has an arc
// a -> b of weight cost(b above a) - cost(a above b) whenever a above b is the cheaper order.
//
// The pipeline, per layer:
//
//   1. COSTS. computeBarCosts: one sweep along x fills the n x n table.
//
//   2. DECOMPOSITION. The strongly connected components of the preference graph. Putting each
//      component in its own best order and the components one after another along the arcs
//      between them is optimal: those arcs all point down, so the pairs across components cost
//      their cheaper order. A component of one bar is solved by that alone: when the graph has no
//      cycle at all, the layer is solved exactly without any search. (mergeComponents puts them
//      together keeping the bars' current order wherever the arcs allow.)
//
//   3. HEURISTIC, per component of 3+ bars (2 cannot form a cycle). The best-known practical
//      approach to the linear ordering problem is local search in the insertion neighbourhood
//      (move one element to its best position: sifting), started from good orders and iterated
//      (Schiavinotto & Stützle 2004; Martí & Reinelt, "The Linear Ordering Problem", 2011). Here,
//      at a cost of O(m^2) per sweep:
//        - two starts: the current order (interactive editing keeps it close to a good one) and
//          the weighted Eades-Lin-Smyth greedy for feedback arc sets (sinks to the bottom,
//          sources to the top, otherwise the bar whose out-weight exceeds its in-weight most);
//        - insertion local search on both, keeping the better (the current order on ties);
//        - a short iterated local search: a few random insertions, local search again, keep the
//          result if not worse. Its length shrinks with m^2 so the whole stays cheap.
//
//   4. PROOF. A lower bound on the component's cost: a packing of the preference graph's
//      3-cycles (every cycle has an arc any order must reverse, and the packing never uses an arc
//      beyond its weight). A component whose heuristic order reaches it is optimal.
//
//   5. MIP. Every component left (cyclic, not proven) goes to the model of horizontalOrderMIP.cpp
//      warm-started with the heuristic's order; all of them in one model (or one model per layer,
//      see HorizontalOrderScope). Its result replaces the heuristic's only if it is not worse; if
//      the solver finds nothing in time, the heuristic's order stays.
//
// The test hooks (HorizontalOrderBackendTestHook.h) can run the MIP alone, as before the
// heuristic existed, or the heuristic alone, to measure each part.
// ==============================================================================================
namespace horizontal_overlapping_internal {

    namespace {

        // A single layer's MIP gets at most this long, and all the layers
        // together the layout's budget (SolveBudget's hyperedge_order_seconds:
        // 4.0 for a full layout, 0.35 after an edit). Both backends return the
        // best solution found so far when the limit is hit.
        constexpr double kSolveTimeLimitSeconds = 1.0;

        // The MIP always gets at least this long, however much of the budget
        // the steps before it took.
        constexpr double kMinimumMipSeconds = 0.01;

        using Clock = std::chrono::steady_clock;

        double msSince(Clock::time_point t) {
            return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
        }

        MIPBackendOverride g_backend_override = MIPBackendOverride::kAuto;
        HorizontalOrderScope g_scope = HorizontalOrderScope::kSingleModel;
        HorizontalOrderPipeline g_pipeline = HorizontalOrderPipeline::kHeuristicThenMip;
        HorizontalOrderStats g_stats;

        // ── The costs of a set of bars, renumbered 0..m-1 ────────────────────────
        //
        // d(i, j) = what bar i above bar j costs more than j above i.
        struct LocalCosts {
            int m = 0;
            std::vector<int> d;

            LocalCosts(const BarCosts& costs, const std::vector<int>& bars)
                : m(static_cast<int>(bars.size()))
                , d(static_cast<size_t>(m) * m, 0)
            {
                for (int i = 0; i < m; ++i)
                    for (int j = 0; j < m; ++j)
                        if (i != j) d[static_cast<size_t>(i) * m + j] = costs.diff(bars[i], bars[j]);
            }

            int D(int i, int j) const { return d[static_cast<size_t>(i) * m + j]; }
        };

        // What 'p' costs above the unavoidable crossings: the pairs it puts in
        // their dearer order.
        long long residual(const LocalCosts& L, const std::vector<int>& p) {
            long long r = 0;
            for (int i = 0; i < L.m; ++i)
                for (int j = i + 1; j < L.m; ++j) {
                    const int d = L.D(p[i], p[j]);
                    if (d > 0) r += d;
                }
            return r;
        }

        // ── Insertion local search (sifting) ─────────────────────────────────────
        //
        // Each bar in turn moves to the position that lowers the cost most
        // (nearest position on ties, none if nothing lowers it). Moving v above
        // u changes the cost by d(v, u); below u, by d(u, v); a bar's every
        // position is tried in O(m). Sweeps until one changes nothing, or the
        // residual reaches 'target'.
        void insertionSearch(const LocalCosts& L, std::vector<int>& p, long long& res, long long target) {
            const int m = L.m;
            bool improved = true;
            while (improved && res > target) {
                improved = false;
                for (int i = 0; i < m && res > target; ++i) {
                    const int v = p[i];
                    long long delta = 0, best = 0;
                    int best_j = i;
                    for (int j = i - 1; j >= 0; --j) {
                        delta += L.D(v, p[j]);
                        if (delta < best) { best = delta; best_j = j; }
                    }
                    delta = 0;
                    for (int j = i + 1; j < m; ++j) {
                        delta += L.D(p[j], v);
                        if (delta < best) { best = delta; best_j = j; }
                    }
                    if (best < 0) {
                        if (best_j < i) std::rotate(p.begin() + best_j, p.begin() + i, p.begin() + i + 1);
                        else std::rotate(p.begin() + i, p.begin() + i + 1, p.begin() + best_j + 1);
                        res += best;
                        improved = true;
                    }
                }
            }
        }

        // ── Eades-Lin-Smyth greedy, weighted ─────────────────────────────────────
        //
        // Repeatedly: bars with no arc leaving them (sinks) go to the bottom,
        // bars with no arc entering them (sources) to the top, and when there
        // are neither, the bar whose leaving weight exceeds its entering weight
        // most goes to the top. Ties go to the lowest number (current order).
        std::vector<int> greedyOrder(const LocalCosts& L) {
            const int m = L.m;
            std::vector<char> alive(m, 1);
            std::vector<long long> out(m, 0), in(m, 0);
            for (int a = 0; a < m; ++a)
                for (int b = 0; b < m; ++b) {
                    const int d = L.D(a, b);
                    if (d < 0) { out[a] -= d; in[b] -= d; } // arc a -> b of weight -d
                }

            std::vector<int> top, bottom;
            int remaining = m;
            auto remove = [&](int v) {
                alive[v] = 0;
                --remaining;
                for (int u = 0; u < m; ++u) {
                    if (!alive[u]) continue;
                    const int d = L.D(v, u);
                    if (d < 0) in[u] += d;       // arc v -> u gone
                    else if (d > 0) out[u] -= d; // arc u -> v gone
                }
            };

            while (remaining > 0) {
                for (bool found = true; found; ) {
                    found = false;
                    for (int v = 0; v < m; ++v)
                        if (alive[v] && out[v] == 0) { bottom.push_back(v); remove(v); found = true; break; }
                }
                for (bool found = true; found; ) {
                    found = false;
                    for (int v = 0; v < m; ++v)
                        if (alive[v] && in[v] == 0) { top.push_back(v); remove(v); found = true; break; }
                }
                if (remaining == 0) break;
                int pick = -1;
                long long best = std::numeric_limits<long long>::min();
                for (int v = 0; v < m; ++v)
                    if (alive[v] && out[v] - in[v] > best) { best = out[v] - in[v]; pick = v; }
                top.push_back(pick);
                remove(pick);
            }
            top.insert(top.end(), bottom.rbegin(), bottom.rend());
            return top;
        }

        // The backend override, taken: it applies to this one call only.
        MIPBackendOverride takeBackendOverride() {
            const MIPBackendOverride backend = g_backend_override;
            g_backend_override = MIPBackendOverride::kAuto;
            return backend;
        }

    } // namespace

    // ── test hooks (see HorizontalOrderBackendTestHook.h) ──────────────────────
    void setHorizontalOrderBackendOverrideForTesting(MIPBackendOverride mode) { g_backend_override = mode; }
    bool isGurobiUsableForHorizontalOrderTesting() { return gurobiUsableForHorizontalOrder(); }
    void setHorizontalOrderScopeForTesting(HorizontalOrderScope scope) { g_scope = scope; }
    HorizontalOrderScope horizontalOrderScope() { return g_scope; }
    void setHorizontalOrderPipelineForTesting(HorizontalOrderPipeline pipeline) { g_pipeline = pipeline; }
    HorizontalOrderPipeline horizontalOrderPipeline() { return g_pipeline; }
    const HorizontalOrderStats& lastHorizontalOrderStats() { return g_stats; }

    // ── computeBarCosts ───────────────────────────────────────────────────────────
    //
    // at(a, b), the crossings with a above b, are
    //   - b's sources strictly inside span(a): their lines come down from the
    //     layer above, past a's bar, to b's lower bar;
    //   - a's targets strictly inside span(b): their lines go down from a's
    //     bar, past b's lower bar.
    // span(e) = [min x, max x] over e's sources and targets.
    //
    // Strictly: a node on an end of span(a) is mostly one of a's own nodes,
    // and the port ordering gives a's port the outer side of it, so a's bar
    // starts there and runs away from the node's other lines: none of them
    // crosses it, and counting it would charge a being above with a crossing
    // that never shows. (A node of the other layer that only shares that x
    // has its line moved aside by the port assignment: no sure crossing either.)
    //
    // The sweep visits, by x, span ends, then nodes, then span starts (so a
    // node on an end of a span is never inside it), keeping the spans open at
    // the current x; each node adds one to the pairs it forms with them.
    BarCosts computeBarCosts(const std::vector<HyperedgePtr>& bars,
        const std::unordered_map<Node*, NodeLayout>& node_layout)
    {
        const int n = static_cast<int>(bars.size());
        BarCosts costs;
        costs.n = n;
        costs.cost.assign(static_cast<size_t>(n) * n, 0);

        enum Kind { kEnd = 0, kSource = 1, kTarget = 2, kStart = 3 };
        struct Event { double x; int kind; int bar; };
        std::vector<Event> events;

        for (int b = 0; b < n; ++b) {
            double lo = std::numeric_limits<double>::max();
            double hi = -std::numeric_limits<double>::max();
            for (const auto& s : bars[b]->getSources()) {
                const double x = node_layout.at(s.get()).x;
                lo = std::min(lo, x); hi = std::max(hi, x);
                events.push_back({ x, kSource, b });
            }
            for (const auto& t : bars[b]->getTargets()) {
                const double x = node_layout.at(t.get()).x;
                lo = std::min(lo, x); hi = std::max(hi, x);
                events.push_back({ x, kTarget, b });
            }
            if (lo < hi) { // a span of no width contains nothing
                events.push_back({ lo, kStart, b });
                events.push_back({ hi, kEnd, b });
            }
        }
        std::sort(events.begin(), events.end(), [](const Event& a, const Event& b) {
            if (a.x != b.x) return a.x < b.x;
            if (a.kind != b.kind) return a.kind < b.kind;
            return a.bar < b.bar;
            });

        std::vector<int> open;          // the spans open at the current x
        std::vector<int> slot(n, -1);   // each one's place in 'open'
        for (const Event& e : events) {
            switch (e.kind) {
            case kStart:
                slot[e.bar] = static_cast<int>(open.size());
                open.push_back(e.bar);
                break;
            case kEnd: {
                const int s = slot[e.bar];
                open[s] = open.back();
                slot[open[s]] = s;
                open.pop_back();
                slot[e.bar] = -1;
                break;
            }
            case kSource: // a source of e.bar inside span(a): a above e.bar crosses it
                for (int a : open) if (a != e.bar) ++costs.at(a, e.bar);
                break;
            case kTarget: // a target of e.bar inside span(a): e.bar above a crosses it
                for (int a : open) if (a != e.bar) ++costs.at(e.bar, a);
                break;
            }
        }
        return costs;
    }

    // ── preferenceComponents ──────────────────────────────────────────────────────
    //
    // Tarjan's algorithm, iterative, on the dense preference graph: O(n^2).
    std::vector<std::vector<int>> preferenceComponents(const BarCosts& costs) {
        const int n = costs.n;
        auto arc = [&](int a, int b) { return a != b && costs.at(a, b) < costs.at(b, a); };

        std::vector<int> index(n, -1), low(n, 0), stack;
        std::vector<char> on_stack(n, 0);
        std::vector<std::pair<int, int>> calls; // (bar, next neighbour to look at)
        std::vector<std::vector<int>> components;
        int counter = 0;

        for (int root = 0; root < n; ++root) {
            if (index[root] != -1) continue;
            index[root] = low[root] = counter++;
            stack.push_back(root);
            on_stack[root] = 1;
            calls.push_back({ root, 0 });

            while (!calls.empty()) {
                const int v = calls.back().first;
                const int w = calls.back().second;
                if (w < n) {
                    ++calls.back().second;
                    if (!arc(v, w)) continue;
                    if (index[w] == -1) {
                        index[w] = low[w] = counter++;
                        stack.push_back(w);
                        on_stack[w] = 1;
                        calls.push_back({ w, 0 });
                    }
                    else if (on_stack[w]) {
                        low[v] = std::min(low[v], index[w]);
                    }
                    continue;
                }
                // Every neighbour of v seen.
                if (low[v] == index[v]) {
                    std::vector<int> component;
                    int u;
                    do {
                        u = stack.back();
                        stack.pop_back();
                        on_stack[u] = 0;
                        component.push_back(u);
                    } while (u != v);
                    std::sort(component.begin(), component.end());
                    components.push_back(std::move(component));
                }
                calls.pop_back();
                if (!calls.empty()) {
                    const int parent = calls.back().first;
                    low[parent] = std::min(low[parent], low[v]);
                }
            }
        }
        return components;
    }

    long long unavoidableCrossings(const BarCosts& costs, const std::vector<int>& bars) {
        long long total = 0;
        for (size_t i = 0; i < bars.size(); ++i)
            for (size_t j = i + 1; j < bars.size(); ++j)
                total += std::min(costs.at(bars[i], bars[j]), costs.at(bars[j], bars[i]));
        return total;
    }

    // ── cycleLowerBound ───────────────────────────────────────────────────────────
    //
    // Greedy packing of 3-cycles a -> b -> c -> a: each takes the smallest
    // weight left on its arcs, which is then taken off all three. Any order
    // reverses at least one arc of every cycle, and the packing never asks an
    // arc for more than its weight, so the sum taken is never more than what
    // the reversed arcs cost. O(m^3).
    long long cycleLowerBound(const BarCosts& costs, const std::vector<int>& bars) {
        const int m = static_cast<int>(bars.size());
        if (m < 3 || m > kBoundMaxBars) return 0;
        std::vector<int> w(static_cast<size_t>(m) * m, 0); // arc weights
        for (int a = 0; a < m; ++a)
            for (int b = 0; b < m; ++b)
                if (a != b) w[static_cast<size_t>(a) * m + b] = std::max(0, -costs.diff(bars[a], bars[b]));
        auto W = [&](int a, int b) -> int& { return w[static_cast<size_t>(a) * m + b]; };

        long long bound = 0;
        for (int a = 0; a < m; ++a)
            for (int b = 0; b < m; ++b) {
                if (W(a, b) == 0) continue;
                for (int c = 0; c < m && W(a, b) > 0; ++c) {
                    if (c == a || c == b || W(b, c) == 0 || W(c, a) == 0) continue;
                    const int t = std::min({ W(a, b), W(b, c), W(c, a) });
                    bound += t;
                    W(a, b) -= t; W(b, c) -= t; W(c, a) -= t;
                }
            }
        return bound;
    }

    // ── heuristicOrder ────────────────────────────────────────────────────────────
    std::vector<int> heuristicOrder(const BarCosts& costs, const std::vector<int>& bars, long long lower_bound) {
        const int m = static_cast<int>(bars.size());
        if (m < 2) return bars;
        const LocalCosts L(costs, bars);

        // Start 1: the current order.
        std::vector<int> best(m);
        std::iota(best.begin(), best.end(), 0);
        long long best_res = residual(L, best);
        insertionSearch(L, best, best_res, lower_bound);

        // Start 2: the greedy. Kept only if strictly better.
        if (best_res > lower_bound) {
            std::vector<int> greedy = greedyOrder(L);
            long long greedy_res = residual(L, greedy);
            insertionSearch(L, greedy, greedy_res, lower_bound);
            if (greedy_res < best_res) { best = std::move(greedy); best_res = greedy_res; }
        }

        // Iterated local search: a few random insertions, local search, keep
        // the result unless worse. Its length shrinks with m^2 (each round is
        // a few O(m^2) sweeps); a fixed seed keeps it reproducible.
        if (best_res > lower_bound && m >= 3) {
            const long long budget = 4'000'000 / (static_cast<long long>(m) * m);
            const int rounds = static_cast<int>(std::clamp<long long>(budget, 10, 100));
            const int moves = std::max(2, m / 16);
            std::mt19937 rng(0x5eedu + static_cast<unsigned>(m));
            std::vector<int> current = best;
            long long current_res = best_res;
            for (int round = 0; round < rounds && best_res > lower_bound; ++round) {
                std::vector<int> candidate = current;
                for (int k = 0; k < moves; ++k) {
                    const int i = static_cast<int>(rng() % static_cast<unsigned>(m));
                    const int j = static_cast<int>(rng() % static_cast<unsigned>(m));
                    if (j < i) std::rotate(candidate.begin() + j, candidate.begin() + i, candidate.begin() + i + 1);
                    else if (j > i) std::rotate(candidate.begin() + i, candidate.begin() + i + 1, candidate.begin() + j + 1);
                }
                long long candidate_res = residual(L, candidate);
                insertionSearch(L, candidate, candidate_res, lower_bound);
                if (candidate_res <= current_res) { current = candidate; current_res = candidate_res; }
                if (candidate_res < best_res) { best = std::move(candidate); best_res = candidate_res; }
            }
        }

        std::vector<int> order(m);
        for (int k = 0; k < m; ++k) order[k] = bars[best[k]];
        return order;
    }

    // ── mergeComponents ───────────────────────────────────────────────────────────
    //
    // A topological order of: each component's order as a chain, plus every
    // preference arc between two components (they form no cycle, the
    // components being strongly connected). Among the bars free to go next,
    // the lowest number (current order) goes first.
    std::vector<int> mergeComponents(const BarCosts& costs, const std::vector<std::vector<int>>& component_orders) {
        const int n = costs.n;
        std::vector<int> component_of(n, -1);
        for (size_t c = 0; c < component_orders.size(); ++c)
            for (int bar : component_orders[c]) component_of[bar] = static_cast<int>(c);

        std::vector<std::vector<int>> next(n);
        std::vector<int> pending(n, 0);
        for (const auto& order : component_orders)
            for (size_t k = 0; k + 1 < order.size(); ++k) {
                next[order[k]].push_back(order[k + 1]);
                ++pending[order[k + 1]];
            }
        for (int a = 0; a < n; ++a)
            for (int b = 0; b < n; ++b)
                if (component_of[a] != component_of[b] && costs.at(a, b) < costs.at(b, a)) {
                    next[a].push_back(b);
                    ++pending[b];
                }

        std::priority_queue<int, std::vector<int>, std::greater<int>> ready;
        for (int v = 0; v < n; ++v) if (pending[v] == 0) ready.push(v);
        std::vector<int> order;
        order.reserve(n);
        while (!ready.empty()) {
            const int v = ready.top();
            ready.pop();
            order.push_back(v);
            for (int u : next[v]) if (--pending[u] == 0) ready.push(u);
        }
        return order;
    }

    // ── orderLayers: the pipeline ─────────────────────────────────────────────────
    void orderLayers(const std::set<int>& layer_ids,
        std::map<int, LayerData>& layers,
        const std::unordered_map<Node*, NodeLayout>& node_layout,
        double total_seconds)
    {
        const Clock::time_point start = Clock::now();
        const MIPBackendOverride backend = takeBackendOverride();
        const HorizontalOrderPipeline pipeline = g_pipeline;
        HorizontalOrderStats stats;

        struct LayerWork {
            LayerData* data = nullptr;
            std::vector<HyperedgePtr> bars; // as they were: bar k is bars[k]
            BarCosts costs;
            std::vector<std::vector<int>> component_orders;
        };
        struct Block {
            LayerWork* layer = nullptr;
            size_t component = 0;
            std::unique_ptr<LinearOrderingMIP> mip;
            long long start_cost = 0;
        };
        std::vector<std::unique_ptr<LayerWork>> work;
        std::vector<Block> blocks;

        // ── 1-2. Costs and components ────────────────────────────────────────
        for (int layer : layer_ids) {
            auto it = layers.find(layer);
            if (it == layers.end() || it->second.outgoing_edges.size() < 2) continue;
            auto w = std::make_unique<LayerWork>();
            w->data = &it->second;
            w->bars = it->second.outgoing_edges;
            w->costs = computeBarCosts(w->bars, node_layout);
            const int n = w->costs.n;
            std::vector<int> current(n);
            std::iota(current.begin(), current.end(), 0);
            stats.crossings_before += orderCost(w->costs, current);
            ++stats.layers;
            stats.bars += n;
            if (pipeline == HorizontalOrderPipeline::kMipOnly) w->component_orders = { current };
            else w->component_orders = preferenceComponents(w->costs);
            work.push_back(std::move(w));
        }
        stats.prepare_ms = msSince(start);

        // ── 3-4. Heuristic and proof ─────────────────────────────────────────
        const Clock::time_point heuristic_start = Clock::now();
        for (auto& w : work) {
            for (size_t c = 0; c < w->component_orders.size(); ++c) {
                std::vector<int>& order = w->component_orders[c];
                if (pipeline == HorizontalOrderPipeline::kMipOnly) {
                    blocks.push_back({ w.get(), c, nullptr, 0 });
                    continue;
                }
                if (order.size() < 3) continue; // no cycle: already in its best order
                ++stats.components;
                stats.largest_component = std::max(stats.largest_component, static_cast<int>(order.size()));
                const long long bound = cycleLowerBound(w->costs, order);
                order = heuristicOrder(w->costs, order, bound);
                const long long extra = orderCost(w->costs, order) - unavoidableCrossings(w->costs, order);
                if (extra <= bound) ++stats.proven_by_bound;
                else if (pipeline == HorizontalOrderPipeline::kHeuristicThenMip) blocks.push_back({ w.get(), c, nullptr, 0 });
            }
            stats.crossings_heuristic += orderCost(w->costs, mergeComponents(w->costs, w->component_orders));
        }
        stats.heuristic_ms = msSince(heuristic_start);

        // ── 5. MIP ───────────────────────────────────────────────────────────
        const Clock::time_point mip_start = Clock::now();
        stats.mip_blocks = static_cast<int>(blocks.size());
        bool all_solved = true;
        auto solveGroup = [&](const std::vector<Block*>& group, double time_limit) {
            mip::Model model;
            for (Block* b : group) {
                const std::vector<int>& order = b->layer->component_orders[b->component];
                b->start_cost = orderCost(b->layer->costs, order);
                b->mip = std::make_unique<LinearOrderingMIP>(b->layer->costs, order);
                b->mip->buildModel(model);
            }
            stats.mip_columns += static_cast<int>(model.col_lower.size());
            stats.mip_rows += static_cast<int>(model.rows.size());
            const mip::SolveResult result = solveHorizontalOrderModel(model,
                std::max(kMinimumMipSeconds, time_limit), backend);
            stats.mip_ran = true;
            if (!result.success) { all_solved = false; return; } // the starts stay
            for (Block* b : group) {
                std::vector<int> order = b->mip->readSolution(result.col_value);
                const long long cost = orderCost(b->layer->costs, order);
                if (cost > b->start_cost) continue; // never worse than its start
                if (cost < b->start_cost) ++stats.mip_improved_blocks;
                b->layer->component_orders[b->component] = std::move(order);
            }
        };
        if (!blocks.empty()) {
            // The layers with a block, in order, each with its blocks.
            std::vector<std::vector<Block*>> by_layer;
            for (Block& b : blocks) {
                if (by_layer.empty() || by_layer.back().front()->layer != b.layer) by_layer.emplace_back();
                by_layer.back().push_back(&b);
            }
            auto remaining = [&] { return total_seconds - std::chrono::duration<double>(Clock::now() - start).count(); };
            if (g_scope == HorizontalOrderScope::kSingleModel) {
                std::vector<Block*> all;
                for (Block& b : blocks) all.push_back(&b);
                solveGroup(all, std::min(remaining(),
                    kSolveTimeLimitSeconds * static_cast<double>(by_layer.size())));
            }
            else {
                for (size_t k = 0; k < by_layer.size(); ++k)
                    solveGroup(by_layer[k], std::min(kSolveTimeLimitSeconds,
                        remaining() / static_cast<double>(by_layer.size() - k)));
            }
        }
        stats.mip_success = stats.mip_ran && all_solved;
        stats.mip_ms = msSince(mip_start);

        // ── Write back ───────────────────────────────────────────────────────
        for (auto& w : work) {
            const std::vector<int> order = mergeComponents(w->costs, w->component_orders);
            stats.crossings_after += orderCost(w->costs, order);
            std::vector<HyperedgePtr> sorted;
            sorted.reserve(order.size());
            for (int bar : order) sorted.push_back(w->bars[bar]);
            w->data->outgoing_edges = std::move(sorted);
        }
        stats.total_ms = msSince(start);
        g_stats = stats;
    }

} // namespace horizontal_overlapping_internal


// ============================================================================
// GraphicalHypergraph::orderHyperedges
//
// Runs the pipeline above on the given layer(s). This must be called after
// assignXCoordinates() and before assignPorts(), since the port-ordering
// policy depends on hyperedge order being already established.
// ============================================================================
namespace hypergraph_logic {
    using namespace horizontal_overlapping_internal;

    void GraphicalHypergraph::orderHyperedges(int layer) {
        orderLayers({ layer }, layers_, node_layout_, solve_budget_.hyperedge_order_seconds);
    }

    void GraphicalHypergraph::orderHyperedges(const std::set<int>& layers) {
        orderLayers(layers, layers_, node_layout_, solve_budget_.hyperedge_order_seconds);
    }
} // namespace hypergraph_logic
