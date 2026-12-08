#include "HorizontalOrderMIP.h"
#include "GurobiRuntime.h"

#include <algorithm>
#include <numeric>
#include <utility>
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
// It orders one block of bars at a time: the pipeline of horizontalOrder.cpp
// hands it the blocks its heuristic could not prove optimal, each with the
// heuristic's order as the warm start.
//
// The paper's crossing variables CT and their big-M constraints (27)-(28) are
// not built: with the nodes' x already fixed here, a pair's crossings are a
// known constant for each of its two orders (BarCosts), so they go straight
// into the objective as the cost of HO (see buildModel). What remains is the
// linear ordering problem, a pure 0-1 program (a MIP without continuous
// columns): same optimum, half the columns, and no big-M weakening the LP
// relaxation.
//
// Solver backend: the model itself (columns + sparse rows, see MipBackend.h)
// is built once, independent of which solver ends up running it. HiGHS is
// always available and is the default/fallback backend. When Gurobi (any
// version, found at run time, see GurobiRuntime.h) is installed and licensed
// on the machine, Gurobi is used instead, since it's substantially faster on
// this kind of model.
// ==============================================================================================
namespace horizontal_overlapping_internal {

    using namespace hypergraph_logic;

    long long orderCost(const BarCosts& costs, const std::vector<int>& order) {
        long long total = 0;
        for (size_t i = 0; i < order.size(); ++i)
            for (size_t j = i + 1; j < order.size(); ++j)
                total += costs.at(order[i], order[j]);
        return total;
    }

    bool gurobiUsableForHorizontalOrder() {
        return gurobiInUse();
    }

    // ── Solve: Gurobi if usable (or forced), else HiGHS ─────────────────────────
    //
    // Normally (kAuto) Gurobi is tried first when this build has it and a
    // valid license is actually present on this machine right now; a Gurobi
    // that fails to run falls back to HiGHS rather than giving up, but one that
    // runs out of time does not (HiGHS would only spend a budget of its own on
    // it: the blocks keep their warm start, as when HiGHS runs out). A forced
    // backend (see HorizontalOrderBackendTestHook.h) skips that auto-detect
    // entirely, for benchmarking one solver in isolation.
    mip::SolveResult solveHorizontalOrderModel(const mip::Model& model, double time_limit,
        MIPBackendOverride backend)
    {
        mip::SolveResult result;
        switch (backend) {
        case MIPBackendOverride::kForceHighs:
            result = mip::solveWithHighs(model, time_limit);
            break;
        case MIPBackendOverride::kForceGurobi:
            result = mip::solveWithGurobi(model, time_limit);
            // No fallback here on purpose: a caller that explicitly forced
            // Gurobi wants to know Gurobi failed, not get a HiGHS number back
            // mislabeled as Gurobi's.
            break;
        case MIPBackendOverride::kAuto:
        default:
            if (gurobiUsableForHorizontalOrder()) {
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

    LinearOrderingMIP::LinearOrderingMIP(const BarCosts& costs, std::vector<int> start)
        : costs_(costs)
        , start_(std::move(start))
    {
    }

    // ── buildModel ────────────────────────────────────────────────────────────────
    //
    // Appends the model (26)-(30), without CT, of this block to 'model'.
    //
    // The block's bars are indexed 0...m-1 by their position in start_. For
    // each pair (p, q) with p < q there is one column:
    //   HO[p][q]  in {0,1}    (HO_{e_p, e_q} in the paper)
    //
    // In the paper, CT[p][q] >= 0 is bounded by
    //   (27): CT[p][q] >= acs(e_p,e_q) + act(e_q,e_p) - M*(1 - HO[p][q])
    //   (28): CT[p][q] >= acs(e_q,e_p) + act(e_p,e_q) - M*HO[p][q]
    // and minimised, so at the optimum, with the counts being constants >= 0,
    //   CT[p][q] = up * HO[p][q] + down * (1 - HO[p][q])
    //   up   = costs.at(e_p, e_q)   (crossings with e_p above e_q)
    //   down = costs.at(e_q, e_p)   (crossings with e_q above e_p)
    // which is linear in HO. The objective (26) is therefore
    //   sum (up - down) * HO[p][q]  +  sum down
    // whose constant part does not change the optimal order. The constraints
    // left are the transitivity ones:
    //   (29): 0 <= HO[p][q] - HO[p][r] + HO[q][r] <= 1  for all p<q<r
    //
    // Warm start: start_ itself, i.e. HO[p][q] = 1 for every p < q -- a
    // feasible integral point by construction. With the pipeline's heuristic
    // that is a good order already; with kMipOnly it is the layer's current
    // order, which interactive use keeps close to a good one and which biases
    // towards NOT reshuffling bars the user didn't ask to move.
    void LinearOrderingMIP::buildModel(mip::Model& model) {
        const int m = static_cast<int>(start_.size());
        col_.assign(m, std::vector<int>(m, -1));
        if (m < 2) return;

        for (int p = 0; p < m; ++p)
            for (int q = p + 1; q < m; ++q)
                col_[p][q] = model.addColumn(0.0, 1.0,
                    static_cast<double>(costs_.diff(start_[p], start_[q])), /*integer=*/true, /*guess=*/1.0);

        // ── Constraint (29): transitivity ─────────────────────────────────────
        //
        // For all p < q < r:  0 <= HO[p][q] - HO[p][r] + HO[q][r] <= 1
        // Each row is built as it is: its three columns are always distinct.
        model.rows.reserve(model.rows.size() + static_cast<size_t>(m) * (m - 1) * (m - 2) / 6);
        for (int p = 0; p < m; ++p)
            for (int q = p + 1; q < m; ++q)
                for (int r = q + 1; r < m; ++r)
                    model.addRow({ col_[p][q], col_[p][r], col_[q][r] }, { 1.0, -1.0, 1.0 }, 0.0, 1.0);
    }

    // ── readSolution ──────────────────────────────────────────────────────────────
    //
    // The block's bars in the order the solution induces: e_p comes before e_q
    // (higher bar) iff HO[p][q] = 1. Each bar scores one point per bar below
    // it; a transitive solution gives every bar a different score.
    std::vector<int> LinearOrderingMIP::readSolution(const std::vector<double>& col_value) const {
        const int m = static_cast<int>(start_.size());
        if (m < 2) return start_;

        std::vector<int> score(m, 0);
        for (int p = 0; p < m; ++p)
            for (int q = p + 1; q < m; ++q) {
                if (col_value[col_[p][q]] > 0.5) ++score[p]; // e_p is above e_q
                else ++score[q];                              // e_q is above e_p
            }

        // Highest score = topmost bar.
        std::vector<int> pos(m);
        std::iota(pos.begin(), pos.end(), 0);
        std::stable_sort(pos.begin(), pos.end(), [&](int a, int b) { return score[a] > score[b]; });

        std::vector<int> order(m);
        for (int k = 0; k < m; ++k) order[k] = start_[pos[k]];
        return order;
    }

} // namespace horizontal_overlapping_internal
