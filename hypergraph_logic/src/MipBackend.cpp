#include "MipBackend.h"
#include "HighsOutcome.h"
#include "GurobiRuntime.h"

// ============================================================================
// HiGHS and Gurobi backends for the models of MipBackend.h. See there.
// ============================================================================

namespace hypergraph_logic::mip {

    // ── HiGHS backend ──────────────────────────────────────────────────────────
    SolveResult solveWithHighs(const Model& m, double time_limit_seconds) {
        SolveResult result;

        HighsModel model;
        HighsLp& lp = model.lp_;
        lp.num_col_ = static_cast<int>(m.col_lower.size());
        lp.num_row_ = static_cast<int>(m.rows.size());
        lp.col_cost_ = m.col_cost;
        lp.col_lower_ = m.col_lower;
        lp.col_upper_ = m.col_upper;
        lp.integrality_ = m.col_integrality;
        lp.sense_ = ObjSense::kMinimize;
        lp.offset_ = 0.0;

        lp.row_lower_.reserve(m.rows.size());
        lp.row_upper_.reserve(m.rows.size());
        lp.a_matrix_.format_ = MatrixFormat::kRowwise;
        lp.a_matrix_.start_.reserve(m.rows.size() + 1);
        for (const auto& row : m.rows) {
            lp.row_lower_.push_back(row.lo);
            lp.row_upper_.push_back(row.hi);
            lp.a_matrix_.index_.insert(lp.a_matrix_.index_.end(), row.idx.begin(), row.idx.end());
            lp.a_matrix_.value_.insert(lp.a_matrix_.value_.end(), row.val.begin(), row.val.end());
            lp.a_matrix_.start_.push_back(static_cast<int>(lp.a_matrix_.index_.size()));
        }
        lp.a_matrix_.num_col_ = lp.num_col_;
        lp.a_matrix_.num_row_ = lp.num_row_;

        Highs highs;
        highs.setOptionValue("output_flag", false);
        highs.setOptionValue("time_limit", time_limit_seconds);
        if (highs.passModel(model) != HighsStatus::kOk) return result;

        // Purely advisory: if HiGHS can't use the guess for any reason, it
        // just falls back to solving from scratch.
        if (m.guess_valid && !m.col_guess.empty()) {
            HighsSolution guess;
            guess.col_value = m.col_guess;
            guess.value_valid = true;
            highs.setSolution(guess);
        }

        // Reaching the time limit is not a failure: run() then returns
        // kWarning and the best solution found so far is still usable.
        const HighsStatus run_status = highs.run();
        if (!highs_outcome::hasUsableSolution(highs, run_status)) {
            result.infeasible = highs.getModelStatus() == HighsModelStatus::kInfeasible;
            return result;
        }

        result.success = true;
        result.col_value = highs.getSolution().col_value;
        result.optimal = highs.getModelStatus() == HighsModelStatus::kOptimal;
        result.mip_gap = highs.getInfo().mip_gap;
        return result;
    }

    // ── Gurobi backend ─────────────────────────────────────────────────────────
    SolveResult solveWithGurobi(const Model& m, double time_limit_seconds) {
        GurobiMip mip;
        mip.lower = m.col_lower;
        mip.upper = m.col_upper;
        mip.cost = m.col_cost;
        if (m.guess_valid) mip.start = m.col_guess;
        mip.binary.reserve(m.col_integrality.size());
        for (HighsVarType t : m.col_integrality) mip.binary.push_back(t == HighsVarType::kInteger);
        mip.rows.reserve(m.rows.size());
        for (const auto& row : m.rows)
            mip.rows.push_back({ row.idx.data(), row.val.data(), static_cast<int>(row.idx.size()), row.lo, row.hi });
        mip.time_limit = time_limit_seconds;

        GurobiSolution solution = solveMipWithGurobi(mip);
        SolveResult result;
        result.success = solution.success;
        result.col_value = std::move(solution.x);
        result.out_of_time = solution.out_of_time;
        return result;
    }

} // namespace hypergraph_logic::mip
