#pragma once

#include "GraphicalHypergraph.h"

#include <string>
#include <unordered_map>

// ============================================================================
// PortAssignmentILP
//
// The integer model that refines the greedy port assignment (portAssignment/)
// as the very last step of GraphicalHypergraph::assignPorts. It takes the
// greedy drawing as its starting solution and looks, within the layout's
// SolveBudget::port_assignment_seconds, for port x's, box x's and dummy-chain
// x's that
//
//   - keep every port order and every box order in a layer, and the side of
//     every bar end a line passes (so the greedy's crossings stay as they are),
//   - keep the vertical segments of a layer gap apart (no vertical overlap),
//     and comfortably apart where there is room,
//   - draw one-source one-target connections straight (fewer jogs), and
//     keep the ports of other hyperedges either aligned or clearly apart
//     (no near-misses),
//   - bring every dummy chain that is the stem of a fork under (or over)
//     the fork's middle,
//   - keep every box centred under its ports and its ports evenly spread,
//     and every lone root or leaf under the middle of its hyperedge,
//   - and stay close to the Brandes-Köpf placement (its gaps and positions).
//
// Dummy chains move as rigid, straight units. The full model is described in
// portAssignmentILP.cpp. The ILP's drawing replaces the greedy one only when
// it scores better on the same objective, so the result is never worse than
// the greedy's by that measure.
//
// This header is the module's only interface outside GraphicalHypergraph: a
// switch to run the layout without the ILP (to compare against the greedy)
// and the report of the last run on this thread.
// ============================================================================

namespace hypergraph_logic::port_assignment_ilp {

    // The terms of the model's objective, measured on a drawing. Lower is
    // better for all but aligned_pairs.
    struct LayoutTerms {
        // A jog is an alignment worth having (as the greedy seeks it): a
        // one-source one-target hyperedge, a dummy chain's end with its
        // hyperedge's ports across, or a source and a target sharing the
        // hyperedge's leftmost or rightmost x. One count per such wish (a chain
        // end is one wish, whichever port across it lines up with).
        int    aligned_pairs = 0;     // wishes met: their pair is on one vertical line
        int    candidate_pairs = 0;   // wishes the model could meet
        int    close_chains = 0;      // neighbouring dummy chains of a layer closer than 2 * MIN_VERTICAL_SEP
        int    fans_broken = 0;       // mirrored lines of a fan with one aligned and the other not
        double fan_asymmetry = 0.0;   // how far mirrored lines' jogs are from mirror images, in block separations
        int    near_misses = 0;       // source/target ports of one hyperedge, across the gap, neither aligned nor block_sep / 2 apart
        double near_miss = 0.0;       // how close those come, in fractions of block_sep / 2
        double fork_offset = 0.0;     // dummy stems away from the middle of their fork, in block separations
        int    overlaps = 0;          // pairs of vertical segments closer than they should be
        double overlap_px = 0.0;      // total missing separation of those pairs
        double clearance_px = 0.0;    // missing clearance beyond that separation, up to 2 * MIN_VERTICAL_SEP
        double asymmetry = 0.0;       // uneven port spacing, in box widths
        double off_centre = 0.0;      // boxes away from the middle of their ports, in box widths
        double off_centre_far = 0.0;  // the part of that beyond a tenth of each box's width
        double terminal_offset = 0.0; // lone roots/leaves away from the middle of their hyperedge, in block separations
        double gap_distortion = 0.0;  // changes of Brandes-Köpf's gaps, in block separations
        double bk_shift = 0.0;        // distance from Brandes-Köpf's x, in block separations
        int    crossings = 0;         // vertical segments through horizontal bars
        int    box_overlaps = 0;      // neighbouring boxes closer than the block separation (or out of order)
        int    crowded_sides = 0;     // box sides with ports closer than w / (2(k + 1)) to each other or to a corner
        int    chain_jogs = 0;        // dummy chains that are not one straight line
        double objective = 0.0;       // the weighted sum the ILP minimises

        int jogs() const { return candidate_pairs - aligned_pairs; }
    };

    struct Report {
        bool        ran = false;      // the ILP was built and handed to a solver
        bool        accepted = false; // its drawing replaced the greedy one
        std::string outcome;          // why it was or was not accepted
        std::string backend;          // "HiGHS" or "Gurobi"
        bool        optimal = false;  // proven optimal (HiGHS only)
        double      mip_gap = -1.0;   // relative gap left (HiGHS only), -1 when unknown
        double      solve_seconds = 0.0;
        bool        warm_start = false; // the greedy drawing was a valid starting point
        int         columns = 0, rows = 0, binaries = 0;
        int         relaxed_chains = 0; // free dummy chains (both ends None) moved after the solve
        int         greedy_relaxed_chains = 0; // the same pass on the greedy drawing, before the model
        LayoutTerms greedy;           // the drawing handed in
        LayoutTerms ilp;              // the ILP's drawing (when it found one)
        LayoutTerms ilp_solved;       // the same, before the free chains were moved
        // The drawing handed in, node by node: only with setKeepGreedyLayout(true).
        std::unordered_map<Node*, NodeLayout> greedy_layout;
    };

    // On by default. Off, assignPorts keeps the greedy drawing and the report
    // is left empty. Process-wide; meant for benchmarks comparing both.
    void setEnabled(bool enabled);
    bool isEnabled();

    // What the last assignPorts on this thread did with the ILP.
    const Report& lastReport();

    // Off by default. On, the report keeps a copy of the greedy drawing the
    // ILP started from, so that a benchmark can show both drawings of one
    // and the same layout. Process-wide.
    void setKeepGreedyLayout(bool keep);

} // namespace hypergraph_logic::port_assignment_ilp
