#pragma once
#include "GraphicalHypergraph.h"
#include "HorizontalOrderMIP.h"
#include "LayoutTypes.h"

#include <map>
#include <set>
#include <unordered_map>
#include <vector>

// ============================================================================
// The vertical order of the horizontal bars in each layer gap: the pipeline
// (heuristic, then the MIP of HorizontalOrderMIP.h). See horizontalOrder.cpp.
//
// Everything below works on the bar numbers of one layer: a bar's position in
// the layer's outgoing_edges when the call started. The pieces are public so
// the tests can check each one on its own.
// ============================================================================

namespace horizontal_overlapping_internal {

    using namespace hypergraph_logic;

    // The crossings of every pair of bars in either order (see BarCosts), in
    // one sweep along x: O((n + p) log(n + p) + K) for n bars with p ends in
    // all, K being the (span, end) pairs that actually meet, plus the n x n
    // table itself.
    BarCosts computeBarCosts(const std::vector<HyperedgePtr>& bars,
        const std::unordered_map<Node*, NodeLayout>& node_layout);

    // The strongly connected components of the preference graph, which has an
    // arc a -> b whenever a above b costs fewer crossings than b above a. Each
    // component lists its bars by ascending number. Any order that keeps every
    // component in its own best order and every arc between two components
    // pointing down is optimal (see mergeComponents).
    std::vector<std::vector<int>> preferenceComponents(const BarCosts& costs);

    // The crossings no order of 'bars' can avoid: the cheaper order of every
    // pair.
    long long unavoidableCrossings(const BarCosts& costs, const std::vector<int>& bars);

    // A lower bound on what any order of 'bars' costs above
    // unavoidableCrossings: a packing of the preference graph's 3-cycles (each
    // one has an arc some order must reverse). 0 past kBoundMaxBars bars.
    constexpr int kBoundMaxBars = 250;
    long long cycleLowerBound(const BarCosts& costs, const std::vector<int>& bars);

    // The heuristic order of 'bars' (given top first, in their current order):
    // the better of the current order and the Eades-Lin-Smyth greedy, each
    // improved by insertion local search (sifting), then a short iterated
    // local search. Stops early when it reaches
    // unavoidableCrossings + 'lower_bound'. Deterministic.
    std::vector<int> heuristicOrder(const BarCosts& costs, const std::vector<int>& bars,
        long long lower_bound = 0);

    // One order of all n bars from each component's own order: every
    // component's order kept, every preference arc between components
    // respected, and otherwise the bars' current order (number) kept.
    std::vector<int> mergeComponents(const BarCosts& costs,
        const std::vector<std::vector<int>>& component_orders);

    // Orders the bars of every given layer, within total_seconds (at most
    // kSolveTimeLimitSeconds of MIP per layer that needs one).
    void orderLayers(const std::set<int>& layer_ids,
        std::map<int, LayerData>& layers,
        const std::unordered_map<Node*, NodeLayout>& node_layout,
        double total_seconds);

} // namespace horizontal_overlapping_internal
