#pragma once

#include "Highs.h"

#include <vector>

// ============================================================================
// MipBackend
//
// The backend-neutral shape of a mixed-integer program (columns + sparse rows)
// and the two solvers that can run it: HiGHS, always available, and Gurobi,
// when it is installed and licensed (see GurobiRuntime.h). Shared by the
// horizontal-order MIP (horizontalOrder.cpp) and the port-assignment MIP
// (portAssignmentMIP.cpp), which build their models once and hand them to
// whichever backend ends up running them.
//
// Both backends stop at the given time limit and still return the best
// solution found so far: with the warm starts both callers give, that is
// never worse than the starting point.
// ============================================================================

namespace hypergraph_logic::mip {

    constexpr double kInf = 1.0e30; // HiGHS' convention for "infinite" bound.

    // Incrementally-built row-wise sparse constraint, plus the finished bounds.
    // One instance == one constraint "lo <= sum(idx[i]*val[i]) <= hi".
    struct SparseRow {
        std::vector<int> idx;
        std::vector<double> val;
        double lo;
        double hi;
    };

    struct Model {
        std::vector<double> col_lower, col_upper, col_cost, col_guess;
        std::vector<HighsVarType> col_integrality;
        std::vector<SparseRow> rows;
        // False when col_guess is not a feasible point: the solve then starts
        // from scratch.
        bool guess_valid = true;

        int addColumn(double lower, double upper, double cost, bool integer, double guess) {
            int idx = static_cast<int>(col_lower.size());
            col_lower.push_back(lower);
            col_upper.push_back(upper);
            col_cost.push_back(cost);
            col_integrality.push_back(integer ? HighsVarType::kInteger : HighsVarType::kContinuous);
            col_guess.push_back(guess);
            return idx;
        }

        void addRow(std::vector<int> idx, std::vector<double> val, double lo, double hi) {
            rows.push_back({ std::move(idx), std::move(val), lo, hi });
        }
    };

    // What a backend hands back: whether it found something usable, and if so
    // the column values.
    struct SolveResult {
        bool success = false;
        std::vector<double> col_value;
        bool out_of_time = false; // Gurobi only: see GurobiSolution::out_of_time
        bool optimal = false;     // HiGHS only: proven optimal (Gurobi does not report it)
        bool infeasible = false;  // HiGHS only: proven to have no feasible point at all
        double mip_gap = -1.0;    // HiGHS only: relative gap left, -1 when unknown
    };

    SolveResult solveWithHighs(const Model& m, double time_limit_seconds);
    SolveResult solveWithGurobi(const Model& m, double time_limit_seconds);

} // namespace hypergraph_logic::mip
