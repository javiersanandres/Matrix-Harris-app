#include "HorizontalOrder.h"
#include "MipBackend.h"
#include "HorizontalOrderBackendTestHook.h"
#include "GurobiRuntime.h"

#include <algorithm>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>


// ==============================================================================================
// This module implements the crossing-minimisation model for the vertical order of hyperedge
// horizontal segments within a single layer, as described in equations (26)–(30) of:
//
//  Fridman, G., Vasiliev, Y., Puhkalo, V., & Ryzhov, V. (2021).
//	"A Mixed-Integer Program for Drawing Orthogonal Hyperedges
//	in a Hierarchical Hypergraph."
//	In: Mathematics 9, no. 16: 1903.
//	DOI: 10.3390/math9161903
//
// The outgoing_edges vector of the layer is re-sorted in-place after the solve
// so that index 0 = topmost (highest y) bar on the canvas.
//
// The paper's crossing variables CT and their big-M constraints (27)-(28) are
// not built: with the nodes' x already fixed here, a pair's crossings are a
// known constant for each of its two orders, so they go straight into the
// objective as the cost of HO (see buildModel). What remains is the linear
// ordering problem, a pure 0-1 ILP: same optimum, half the columns, and no
// big-M weakening the LP relaxation.
//
// Solver backend: the model itself (columns + sparse rows, see MipBackend.h)
// is built once, independent of which solver ends up running it. HiGHS is
// always available and is the default/fallback backend. When Gurobi (any
// version, found at run time, see GurobiRuntime.h) is installed and licensed
// on the machine, Gurobi is used instead, since it's substantially faster on
// this kind of ILP.
//
// One model per layer, or one for all of them: the layers' orders are
// independent (each layer's crossings only depend on its own bars), so the
// models of several layers can be solved one by one or stacked into a single
// block-diagonal model and solved once. Both give the same optimum; which one
// computeLayout uses is the faster one on the benchmarks (see
// HorizontalOrderBackendTestHook.h and horizontalOrderResults.cpp).
// ==============================================================================================
namespace horizontal_overlapping_internal {

    using namespace hypergraph_logic;

    namespace {

        // Both backends are capped at this budget: orderHyperedges() runs
        // interactively (after edits, on layout refresh, etc.), so a solver
        // that ran unbounded on a pathological instance would freeze the UI.
        // Both HiGHS and Gurobi return whatever incumbent they've found so
        // far when the limit is hit, not a hard failure -- solve() below
        // accepts that "good enough" solution the same way it would accept a
        // proven optimum. A single layer's ILP gets at most 1.0 second, and all
        // the layers together the layout's budget (SolveBudget's
        // hyperedge_order_seconds: 5.0 for a full layout, 0.35 after an edit).
        constexpr double kSolveTimeLimitSeconds = 1.0;

        bool gurobiUsable() {
            return gurobiInUse();
        }

    } // namespace

    // ── test hooks (see HorizontalOrderBackendTestHook.h) ──────────────────────
    ILPBackendOverride g_backend_override = ILPBackendOverride::kAuto;
    HorizontalOrderScope g_scope = HorizontalOrderScope::kSingleModel;

    void setHorizontalOrderBackendOverrideForTesting(ILPBackendOverride mode) {
        g_backend_override = mode;
    }

    bool isGurobiUsableForHorizontalOrderTesting() {
        return gurobiUsable();
    }

    void setHorizontalOrderScopeForTesting(HorizontalOrderScope scope) {
        g_scope = scope;
    }

    HorizontalOrderScope horizontalOrderScope() {
        return g_scope;
    }

    // ── Solve: Gurobi if usable (or forced), else HiGHS ─────────────────────────
    //
    // Normally (kAuto) Gurobi is tried first when this build has it and a
    // valid license is actually present on this machine right now; a Gurobi
    // that fails to run falls back to HiGHS rather than giving up, but one that
    // runs out of time does not (HiGHS would only spend a budget of its own on
    // it: the layers keep their order, as when HiGHS runs out). A forced backend
    // (see HorizontalOrderBackendTestHook.h) skips that auto-detect entirely,
    // for benchmarking one solver in isolation; it is read once here and
    // reset immediately so it can never apply to a later call.
    static mip::SolveResult solveModel(const mip::Model& model, double time_limit) {
        ILPBackendOverride backend = g_backend_override;
        g_backend_override = ILPBackendOverride::kAuto;

        mip::SolveResult result;
        switch (backend) {
        case ILPBackendOverride::kForceHighs:
            result = mip::solveWithHighs(model, time_limit);
            break;
        case ILPBackendOverride::kForceGurobi:
            result = mip::solveWithGurobi(model, time_limit);
            // No fallback here on purpose: a caller that explicitly forced
            // Gurobi wants to know Gurobi failed, not get a HiGHS number back
            // mislabeled as Gurobi's.
            break;
        case ILPBackendOverride::kAuto:
        default:
            if (gurobiUsable()) {
                result = mip::solveWithGurobi(model, time_limit);
            }
            // HiGHS steps in when Gurobi is not there or failed to run; not when it ran
            // out of time, which HiGHS would only repeat with a budget of its own.
            if (!result.success && !result.out_of_time) {
                result = mip::solveWithHighs(model, time_limit);
            }
            break;
        }
        return result;
    }

    HorizontalOrderSolver::HorizontalOrderSolver(
        int layer,
        std::map<int, LayerData>& layers,
        const std::unordered_map<Node*, NodeLayout>& node_layout,
        double time_limit_seconds)
        : layer_(layer)
        , time_limit_seconds_(time_limit_seconds)
        , layer_data_(layers.at(layer))
        , node_layout_(node_layout)
    {
    }

    // ── Span computation ──────────────────────────────────────────────────────────
    //
    // span(e) = [min x(v), max x(v)]  over all v in S(e) union T(e).
    // Node x-coordinates come from node_layout_ which is populated by
    // assignXCoordinates() before this step is called.
    HorizontalOrderSolver::Span HorizontalOrderSolver::computeSpan(const HyperedgePtr& edge) const {
        double lo = std::numeric_limits<double>::max();
        double hi = -std::numeric_limits<double>::max();
        for (const auto& s : edge->getSources()) {
            double x = node_layout_.at(s.get()).x;
            lo = std::min(lo, x);
            hi = std::max(hi, x);
        }
        for (const auto& t : edge->getTargets()) {
            double x = node_layout_.at(t.get()).x;
            lo = std::min(lo, x);
            hi = std::max(hi, x);
        }
        return { lo, hi };
    }


    // ── Crossing auxiliary counts ─────────────────────────────────────────────────
    //
    // acs(e1, e2): sources of e2 whose x lies strictly inside span(e1).
    // act(e1, e2): targets of e2 whose x lies strictly inside span(e1).
    //
    // Strictly: a node on an end of span(e1) is mostly one of e1's own nodes,
    // and the port ordering gives e1's port the outer side of it, so e1's bar
    // starts there and runs away from the node's other lines: none of them
    // crosses it, and counting it would charge e1 being above with a crossing
    // that never shows. (A node of the other layer that only shares that x
    // has its line moved aside by the port assignment: no sure crossing either.)
    //
    // Both take span(e1) already computed: buildModel() computes each edge's
    // span once, instead of once per pair it is in.
    int HorizontalOrderSolver::acs(const Span& s1, const HyperedgePtr& e2) const {
        int count = 0;
        for (const auto& src : e2->getSources()) {
            double x = node_layout_.at(src.get()).x;
            if (x > s1.lo && x < s1.hi) ++count;
        }
        return count;
    }

    int HorizontalOrderSolver::act(const Span& s1, const HyperedgePtr& e2) const {
        int count = 0;
        for (const auto& tgt : e2->getTargets()) {
            double x = node_layout_.at(tgt.get()).x;
            if (x > s1.lo && x < s1.hi) ++count;
        }
        return count;
    }


    // ── buildModel ────────────────────────────────────────────────────────────────
    //
    // Appends the model (26)-(30), without CT, of this layer to 'model'.
    //
    // Both backends need the variables indexed, so we do the following:
    // Edges are indexed 0...n-1 in the order they appear in outgoing_edges.
    // For each pair (i, j) with i < j we create:
    //   HO[i][j]  in {0,1}    (HO_{e_i, e_j} in the paper)
    //
    // In the paper, CT[i][j] >= 0 is bounded by
    //   (27): CT[i][j] >= acs(e_i,e_j) + act(e_j,e_i) - M*(1 - HO[i][j])
    //   (28): CT[i][j] >= acs(e_j,e_i) + act(e_i,e_j) - M*HO[i][j]
    // and minimised, so at the optimum, with the counts being constants >= 0,
    //   CT[i][j] = up * HO[i][j] + down * (1 - HO[i][j])
    //   up   = acs(e_i,e_j) + act(e_j,e_i)   (crossings with e_i above e_j)
    //   down = acs(e_j,e_i) + act(e_i,e_j)   (crossings with e_j above e_i)
    // which is linear in HO. The objective (26) is therefore
    //   sum (up - down) * HO[i][j]  +  sum down
    // whose constant part does not change the optimal order. The constraints
    // left are the transitivity ones:
    //   (29): 0 <= HO[i][j] - HO[i][k] + HO[j][k] <= 1  for all i<j<k
    //
    // The columns are appended after whatever 'model' already holds, so the
    // models of several layers can share one Model (see orderLayersTogether).
    void HorizontalOrderSolver::buildModel(mip::Model& model) {
        auto& edges = layer_data_.outgoing_edges;
        int n = static_cast<int>(edges.size());
        HO_idx_.assign(n, std::vector<int>(n, -1));

        // Nothing to order with fewer than two edges.
        if (n < 2) return;

        // Warm start from the layer's CURRENT hyperedge order, i.e. exactly
        // what's already in outgoing_edges before this call reorders it.
        // Interactive use means a good order will typically already exist
        // (either from a previous solve, or from the user's own edits), so
        // treating it as a seed rather than solving from scratch every time
        // both speeds up the solve and biases towards NOT reshuffling edges
        // the user didn't ask to move. Edges are indexed 0..n-1 by their
        // CURRENT position, so "e_i before e_j" for every i<j pair is true
        // BY CONSTRUCTION here -- the guess is simply HO[i][j]=1 for all
        // i<j. That makes this a genuinely feasible integral starting
        // solution (the current order, unchanged), not just a rough hint.

        // Each edge's span, once.
        std::vector<Span> spans;
        spans.reserve(n);
        for (const auto& e : edges) spans.push_back(computeSpan(e));

        for (int i = 0; i < n; ++i) {
            for (int j = i + 1; j < n; ++j) {
                // The pair's crossings in each of its two orders.
                const double up = static_cast<double>(acs(spans[i], edges[j]) + act(spans[j], edges[i]));
                const double down = static_cast<double>(acs(spans[j], edges[i]) + act(spans[i], edges[j]));

                // Guess: keep the current order, i.e. HO[i][j] = 1 (e_i, at
                // the smaller CURRENT index, stays above e_j).
                HO_idx_[i][j] = model.addColumn(0.0, 1.0, up - down, /*integer=*/true, /*guess=*/1.0);
            }
        }

        // ── Constraint (29): transitivity ─────────────────────────────────────
        //
        // For all i < j < k:  0 <= HO[i][j] - HO[i][k] + HO[j][k] <= 1
        // Each row is built as it is: its three columns are always distinct.
        model.rows.reserve(model.rows.size() + static_cast<size_t>(n) * (n - 1) * (n - 2) / 6);
        for (int i = 0; i < n; ++i)
            for (int j = i + 1; j < n; ++j)
                for (int k = j + 1; k < n; ++k)
                    model.addRow({ HO_idx_[i][j], HO_idx_[i][k], HO_idx_[j][k] }, { 1.0, -1.0, 1.0 }, 0.0, 1.0);
    }

    // ── applySolution ─────────────────────────────────────────────────────────────
    //
    // Re-sorts outgoing_edges by the order the solution induces:
    // e_i comes before e_j (higher bar) iff HO[i][j] = 1.
    void HorizontalOrderSolver::applySolution(const std::vector<double>& col_value) {
        auto& edges = layer_data_.outgoing_edges;
        int n = static_cast<int>(edges.size());
        if (n < 2) return;

        std::vector<double> score(n, 0.0);
        for (int i = 0; i < n; ++i) {
            for (int j = i + 1; j < n; ++j) {
                double ho = col_value[HO_idx_[i][j]];
                if (ho > 0.5) {
                    score[i] += 1.0; // e_i is above e_j
                }
                else {
                    score[j] += 1.0; // e_j is above e_i
                }
            }
        }

        // Sort indices by descending score: highest score = topmost bar.
        std::vector<int> order(n);
        for (int i = 0; i < n; i++) order[i] = i;
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            return score[a] > score[b];
            });

        // Apply the sort to outgoing_edges.
        std::vector<HyperedgePtr> sorted_edges(n);
        for (int rank = 0; rank < n; ++rank)
            sorted_edges[rank] = edges[order[rank]];
        edges = std::move(sorted_edges);
    }

    // ── solve ─────────────────────────────────────────────────────────────────────
    //
    // This layer's model on its own.
    void HorizontalOrderSolver::solve() {
        if (layer_data_.outgoing_edges.size() < 2) return;

        mip::Model model;
        buildModel(model);
        mip::SolveResult result = solveModel(model, time_limit_seconds_);

        // The ILP could not be resolved in time and therefore
        // the previous order is preserved.
        if (!result.success) return;
        applySolution(result.col_value);
    }

    // ── orderLayersTogether ───────────────────────────────────────────────────────
    //
    // The models of every given layer stacked into one, solved once. The budget
    // is the one the layers would have had one by one: kSolveTimeLimitSeconds
    // per layer, total_seconds at most.
    void orderLayersTogether(const std::set<int>& layer_ids,
        std::map<int, LayerData>& layers,
        const std::unordered_map<Node*, NodeLayout>& node_layout,
        double total_seconds)
    {
        std::vector<std::unique_ptr<HorizontalOrderSolver>> solvers;
        mip::Model model;
        for (int layer : layer_ids) {
            auto it = layers.find(layer);
            if (it == layers.end() || it->second.outgoing_edges.size() < 2) continue;
            solvers.push_back(std::make_unique<HorizontalOrderSolver>(
                layer, layers, node_layout, total_seconds));
            solvers.back()->buildModel(model);
        }
        if (solvers.empty()) return;

        const double time_limit = std::min(total_seconds,
            kSolveTimeLimitSeconds * static_cast<double>(solvers.size()));
        mip::SolveResult result = solveModel(model, time_limit);
        if (!result.success) return; // every layer keeps its order
        for (auto& solver : solvers) solver->applySolution(result.col_value);
    }

    // ── orderLayerAlone ───────────────────────────────────────────────────────────
    //
    // One layer's model on its own, within time_limit_seconds. Layers that do
    // not exist or have fewer than two bars are left as they are.
    void orderLayerAlone(int layer,
        std::map<int, LayerData>& layers,
        const std::unordered_map<Node*, NodeLayout>& node_layout,
        double time_limit_seconds)
    {
        auto it = layers.find(layer);
        if (it == layers.end() || it->second.outgoing_edges.size() < 2) return;
        HorizontalOrderSolver(layer, layers, node_layout, time_limit_seconds).solve();
    }
} // namespace horizontal_overlapping_internal


// ============================================================================
// GraphicalHypergraph::orderHyperedges
//
// Constructs a HorizontalOrderSolver for the given layer and delegates
// immediately. This must be called after assignXCoordinates() and before
// assignPorts(), since the port-ordering policy depends on hyperedge order
// being already established.
//
// The set overload orders several layers, either one model per layer or a
// single model for all of them (see horizontalOrderScope()).
// ============================================================================
namespace hypergraph_logic {
    using namespace horizontal_overlapping_internal;

    void GraphicalHypergraph::orderHyperedges(int layer) {
        orderLayerAlone(layer, layers_, node_layout_,
            std::min(kSolveTimeLimitSeconds, solve_budget_.hyperedge_order_seconds));
    }

    // One model per layer: each gets an even share of the budget, one second
    // at most.
    void GraphicalHypergraph::orderHyperedges(const std::set<int>& layers) {
        const double total_seconds = solve_budget_.hyperedge_order_seconds;
        if (horizontalOrderScope() == HorizontalOrderScope::kSingleModel) {
            orderLayersTogether(layers, layers_, node_layout_, total_seconds);
            return;
        }
        const double per_layer = std::min(kSolveTimeLimitSeconds,
            total_seconds / static_cast<double>(std::max<size_t>(1, layers.size())));
        for (int layer : layers)
            orderLayerAlone(layer, layers_, node_layout_, per_layer);
    }
} // namespace hypergraph_logic
