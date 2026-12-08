#pragma once
#include "HorizontalOrderBackendTestHook.h"
#include "MipBackend.h"

#include <vector>

namespace horizontal_overlapping_internal {

    // ── BarCosts ──────────────────────────────────────────────────────────────
    //
    // The crossings of one layer gap's bars, pair by pair, in either order:
    // at(a, b) is the number of crossings between bars a and b when a lies
    // above b. Bars are numbered by their position in the layer's
    // outgoing_edges when the costs were computed (see computeBarCosts in
    // HorizontalOrder.h).
    struct BarCosts {
        int n = 0;
        std::vector<int> cost; // n x n, row-major

        int at(int a, int b) const { return cost[static_cast<size_t>(a) * n + b]; }
        int& at(int a, int b) { return cost[static_cast<size_t>(a) * n + b]; }

        // What putting a above b costs more than b above a (antisymmetric).
        int diff(int a, int b) const { return at(a, b) - at(b, a); }
    };

    // The crossings of 'order' (bar numbers, top first): the sum of
    // at(order[i], order[j]) over i < j.
    long long orderCost(const BarCosts& costs, const std::vector<int>& order);

    // ── LinearOrderingMIP ─────────────────────────────────────────────────────
    //
    // The model of equations (26)-(30) of Fridman et al. (2021) for one block of
    // bars (a whole layer, or one component of its preference graph), without
    // the paper's CT variables (see horizontalOrderMIP.cpp):
    //
    //   HO_{a,b} in {0,1}   1 if a is higher than b, for every pair of the block
    //
    // warm-started with the order it is given.
    class LinearOrderingMIP {
    public:
        // start: the block's bars, top first, in the order the solve starts from.
        LinearOrderingMIP(const BarCosts& costs, std::vector<int> start);

        // Appends the block's columns and rows to 'model', after whatever it
        // already holds (several blocks can share one model).
        void buildModel(hypergraph_logic::mip::Model& model);

        // The block's bars in the order the solved column values give.
        std::vector<int> readSolution(const std::vector<double>& col_value) const;

        const std::vector<int>& start() const { return start_; }

    private:
        const BarCosts& costs_;
        std::vector<int> start_;
        // Column of HO[p][q] (p < q, positions in start_) in the model.
        std::vector<std::vector<int>> col_;
    };

    // Solves 'model' with the backend asked for: kAuto is Gurobi when it is
    // usable, HiGHS otherwise (or when Gurobi fails to run).
    hypergraph_logic::mip::SolveResult solveHorizontalOrderModel(
        const hypergraph_logic::mip::Model& model, double time_limit_seconds, MIPBackendOverride backend);

    // Gurobi compiled in and licensed on this machine right now.
    bool gurobiUsableForHorizontalOrder();

} // namespace horizontal_overlapping_internal
