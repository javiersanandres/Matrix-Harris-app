#include "portAssignment/PortAssignmentInternal.h"

#include <memory>
#include <unordered_map>
#include <vector>

// ====================================================================================
// This module implements the port assignment logic. This is almost the final step
// of the layout process and also the last complicated part of the implementation.
// In this file, we not only assing the ports to the hyperedges, but also prevent
// overlapping of vertical segments of hyperedges in the same layer. Many ideas of
// this implementation are based on the paper below, but I have developed my own
// approach to solve the problem, since the paper throws us to the lions by leaving
// many details out of the text.
// 
//	Fridman, G., Vasiliev, Y., Puhkalo, V., & Ryzhov, V. (2021).
//	"A Mixed-Integer Program for Drawing Orthogonal Hyperedges
//	in a Hierarchical Hypergraph." 
//	In: Mathematics 9, no. 16: 1903.
//	DOI: 10.3390/math9161903
// 
// ====================================================================================
//
// The steps live in src/portAssignment/ (see PortAssignmentInternal.h for the
// map of files); this file only runs them, in order.
// ====================================================================================

// ============================================================================
// GraphicalHypergraph::assignPorts
// 
// Runs the port-assignment pipeline in three passes over the whole graph:
//   1. buildPorts(false)         — order and symmetrically space ports on
//                                   every layer pair, with jog-reduction
//                                   deferred (see straightenDummyChains()).
//   2. placeDummyChains()        — settle every dummy chain's to a position
//                                  where it is better placed.
//                                              
//   3. reduceHorizontalJogs() /
//      solveVerticalOverlaps()   — Solves conflicts and reduces jogs.
//   4. recentring and straightening passes, then refinePortsWithMIP(), which
//      takes the greedy drawing as the start of an integer model and keeps
//      the model's drawing when it is better (portAssignmentMIP.cpp).
// ============================================================================
namespace hypergraph_logic {
    using namespace port_assignment_internal;

    void GraphicalHypergraph::assignPorts() {
        int layer_count = static_cast<int>(layers_.size());

        // Brandes-Köpf's x, before any step below moves a box: what the MIP
        // refinement keeps the drawing close to.
        std::unordered_map<Node*, double> bk_x;
        for (const auto& [layer, data] : layers_)
            for (const auto& node : data.nodes) bk_x[node.get()] = node_layout_[node.get()].x;

        std::vector<std::unique_ptr<PortAssigner>> assigners(layer_count > 0 ? layer_count - 1 : 0);
        std::vector<double> min_spacing(assigners.size(), MIN_VERTICAL_SEP);
        for (int layer = 0; layer < layer_count - 1; layer++) {
            if (layers_.at(layer).outgoing_edges.empty()) continue;
            assigners[layer] = std::make_unique<PortAssigner>(layer, layers_, node_layout_, layout_settings_.block_sep);
            min_spacing[layer] = assigners[layer]->buildPorts();
        }

        std::vector<PortAssigner*> assigner_ptrs(assigners.size());
        for (size_t i = 0; i < assigners.size(); ++i) assigner_ptrs[i] = assigners[i].get();
        placeDummyChains(assigner_ptrs, min_spacing);

        for (int layer = 0; layer < layer_count - 1; layer++) {
            if (!assigners[layer]) continue;
            min_spacing[layer] = std::min(min_spacing[layer], assigners[layer]->reduceHorizontalJogs());
            assigners[layer]->solveVerticalOverlaps(min_spacing[layer]);
        }
        recentreNodesUnderPorts();
        straightenSingleLinkChains();
        centerSingleHyperedgeTerminalNodes(assigner_ptrs);
        restoreFanSymmetry();
        keepPortsApart();
        refinePortsWithMIP(bk_x);
    }

} // namespace hypergraph_logic
