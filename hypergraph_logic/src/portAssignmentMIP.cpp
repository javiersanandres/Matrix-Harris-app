#include "PortAssignmentMIP.h"
#include "GraphicalHypergraph.h"
#include "MipBackend.h"
#include "GurobiRuntime.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// ====================================================================================
// This module implements the integer model that refines the greedy port assignment
// of portAssignment/. The greedy drawing is its starting solution; the model
// then moves ports, boxes and dummy chains to trade, with explicit weights, the
// aesthetic criteria the greedy follows rule by rule.
//
// Given (all fixed before this step):
//   - the order of the boxes in every layer and of the ports on every box side,
//   - the vertical order of the bars of every layer gap (outgoing_edges),
//   - Brandes-Köpf's x of every box, X̂ (taken before any port step moves them).
//
// Variables:
//   X_u   x of every unit: a real box, or a whole dummy chain (rigid and
//         straight: all its members and their ports share X_u).
//   x_p   x of every port of a real box (a dummy's ports are its chain's X_u).
//   z_ab  binary: source port a and target port b of the same hyperedge are
//         on one vertical line. For a hyperedge with one source and one
//         target in the gap that is a straight line instead of a jog; for any
//         other hyperedge it only exempts the pair from the near-miss penalty.
//   ν_ab  how far two unaligned ports of a multi-port hyperedge fall short of
//         τ = block_sep / 2 apart (a near-miss), with a side binary each.
//   y_ab  binary: which side of each other two vertical segments that could
//         overlap are (only for the pairs whose side does not decide a crossing,
//         see below; the others keep the greedy's side).
//   σ_ab  missing separation of two vertical segments (soft, heavily priced),
//   κ_ab  missing clearance beyond it, up to a comfortable distance (lightly priced).
//   plus one column per absolute value of the objective.
//
// Hard constraints:
//   - Trust region:    X̂_u - block_sep <= X_u <= X̂_u + block_sep (Brandes-Köpf
//                      draws chains straight: one X̂ per chain), widened to
//                      contain the greedy's X_u so that it stays a valid start.
//   - Layer order:     X_b - X_a >= (w_a + w_b)/2 + block_sep for neighbours;
//                      max((w_a + w_b)/2, MIN_VERTICAL_SEP) when both are
//                      dummies (two lines: the gaps' overlap pairs keep them
//                      apart and reward clearance between them).
//   - Ports on box:    X_v - w_v/2 + m <= x_p <= X_v + w_v/2 - m, m = w_v / (2(k + 1))
//                      for a side with k ports (half its even spacing).
//   - Port order:      x_{p(i+1)} - x_{p(i)} >= 3 w_v / (4(k + 1)) on a side with k
//                      ports: three quarters of its even spacing, and
//                      never under MIN_PORT_SPACING.
//   - Alignment:       z_ab = 1  =>  x_a = x_b   (big-M, at most one per port).
//
// Soft constraint (no vertical overlap): upper port a of edge e and lower port b
// of edge f with ord(e) > ord(f) (e's bar below f's) have vertical segments
// sharing a height range, so |x_a - x_b| >= S - σ_ab - κ_ab, with σ_ab <= s
// up to the least separation s and κ_ab <= S - s from there to a comfortable
// clearance S (= 2 * MIN_VERTICAL_SEP, as the greedy's clarity pushes): two
// lines that must not overlap are also rewarded for standing well apart.
// When a is an end of e's bar or b an end of f's, which side the other one is
// decides a crossing, so that side is the greedy's (fixed); otherwise y_ab
// picks it.
//
// Objective (minimised):
//     W_OVERLAP · Σ σ                         missing separation, px
//   + W_CLEAR   · Σ κ                         missing clearance beyond it, px
//   + W_JOG     · Σ (1 - z)                   jogs left: alignments worth having and not
//                 met, as reduceHorizontalJogs and resolveChainEnd seek them: a
//                 hyperedge with one source and one target in the gap (aligned,
//                 its bar disappears), a dummy chain's end with any port of its
//                 hyperedge across (one per chain end), and a source and a target
//                 sharing the hyperedge's leftmost or rightmost x. Other pairs of
//                 a multi-port hyperedge only avoid near-misses
//   + W_NEAR    · Σ ν / τ                      near-misses: two ports of one multi-port
//                 hyperedge, across the gap, neither aligned nor at least τ
//                 apart (they look like a failed alignment)
//   + W_FORK    · Σ |x_s - (x_first + x_last)/2| / block_sep   the stem of a fork
//                 (the only port of a hyperedge on one side of the gap, two or
//                 more on the other) away from the middle of the other side,
//                 when the stem is a dummy chain, the span of the ports above
//                 the chain's top end and that of the ports below its bottom end
//                 overlap in the greedy drawing, and the chain can reach the
//                 fork's middle (or else its median): the line descends from
//                 the middle of the fork. Any other dummy stem is
//                 a chain end that wants to line up with one of the fork's ports
//   + W_CENTRE  · Σ |X_v - (first + last)/2| / w_v   box away from the middle of its
//                 ports, each side apart (target ports, source ports),
//                 and W_CENTRE_FAR more for what exceeds a tenth of its width
//                 (so one box far off costs more than two half as far)
//   + W_SYMMETRY· Σ |x_{i-1} - 2x_i + x_{i+1}| / w_v  uneven port spacing (box edges as x_0, x_{k+1})
//   + W_TERMINAL· Σ |x_t - (x_first + x_last)/2| / block_sep   a lone root or leaf
//                 away from the middle of its hyperedge's other ends (the rule of
//                 centerSingleHyperedgeTerminalNodes, for two or more ends; first
//                 and last are known, as those ends lie on the other layer, in its order)
//   + W_GAP     · Σ |(X_b - X_a) - (X̂_b - X̂_a)| / block_sep   Brandes-Köpf's gaps
//   + W_BK      · Σ |X - X̂| / block_sep       small pull to Brandes-Köpf
//
// The same terms are measured on both drawings (measure()); the MIP's replaces
// the greedy's only when its objective is lower.
// ====================================================================================

namespace hypergraph_logic::port_assignment_mip {

    namespace {
        std::atomic<bool> g_enabled{ true };
        std::atomic<bool> g_keep_greedy{ false };
        thread_local Report g_report;
    }

    void setEnabled(bool enabled) { g_enabled = enabled; }
    bool isEnabled() { return g_enabled; }
    const Report& lastReport() { return g_report; }
    void setKeepGreedyLayout(bool keep) { g_keep_greedy = keep; }
    static bool keepGreedyLayout() { return g_keep_greedy; }

    // The writable report, for refinePortsWithMIP below.
    static Report& currentReport() { return g_report; }

} // namespace hypergraph_logic::port_assignment_mip

namespace port_assignment_mip_internal {

    using namespace hypergraph_logic;
    using port_assignment_mip::LayoutTerms;
    using port_assignment_mip::Report;

    // ── Weights ───────────────────────────────────────────────────────────────
    //
    // One unaligned source/target pair (a jog) is the unit. In that unit:
    //   - every px of missing separation between two vertical segments costs
    //     ten jogs, so overlaps are only accepted when there is no room at all;
    //   - beyond that separation, every px short of a comfortable clearance
    //     (2 * MIN_VERTICAL_SEP) costs a tenth of a jog: ten px more room
    //     between two lines that share heights is worth one jog;
    //   - two ports of a multi-port hyperedge one px apart (a near-miss)
    //     cost one jog, fading to nothing at block_sep / 2 apart;
    //   - the stem of a fork one block separation away from the fork's middle
    //     costs one;
    //   - a box off the middle of its ports by a fifth of its width costs one;
    //   - moving a port by a quarter of its box's width off even spacing (about
    //     one unit of second differences) costs about one jog: the greedy
    //     aligns a port up to block_sep / 2 away (30 px on a 100 px box), so a
    //     jog is removed when its port stays that close to where symmetry wants it;
    //   - a lone root or leaf one block separation away from the middle of its
    //     hyperedge costs one: it is centred there unless being aligned under
    //     one of the other ends moves it by less;
    //   - changing a Brandes-Köpf gap by one block separation costs a fifth;
    //   - and every block separation away from Brandes-Köpf's x, a fiftieth.
    constexpr double W_OVERLAP = 10.0;
    constexpr double W_CLEAR = 0.1;
    constexpr double W_JOG = 1.0;
    constexpr double W_NEAR = 1.0;
    constexpr double W_FORK = 1.0;
    // Two mirrored lines of a fan (see collectFans) whose jogs are not
    // mirror images: one block separation of difference costs one jog.
    constexpr double W_FAN = 1.0;
    constexpr double W_CENTRE = 5.0;
    // Beyond kCentreNear of its width off the middle of its ports, a box costs
    // this much more per width: twice the slope in all. One box far off is
    // then worse than two boxes each half as far, so the model spreads what
    // it cannot remove instead of leaving it all on one box.
    constexpr double W_CENTRE_FAR = 5.0;
    constexpr double kCentreNear = 0.1;
    constexpr double W_SYMMETRY = 3.0;
    // A box side the greedy drew symmetric (evenly spaced, centred) with no line
    // of another hyperedge close by: what the greedy got right is kept, so its
    // symmetry weighs ten times more (3.3 px of second differences on a 100 px
    // box cost one jog). Missing separation (W_OVERLAP, 10 per px) still weighs
    // more: a conflict is still avoided first.
    constexpr double W_SYMMETRY_KEPT = 30.0;
    constexpr double W_TERMINAL = 1.0;
    constexpr double W_GAP = 0.2;
    constexpr double W_BK = 0.02;

    // The clearance two vertical segments that share heights are rewarded
    // for, as the greedy keeps it (pushForClarity, solveBothEndsNone).
    constexpr double kComfortableSep = 2.0 * MIN_VERTICAL_SEP;
    // The room a free chain (both ends None) keeps from other lines when it is
    // moved after the solve (relaxFreeChains), when there is room for it.
    constexpr double kFreeChainSep = 3.0 * MIN_VERTICAL_SEP;

    // Two x's closer than this are the same x (as for aligned ports).
    constexpr double kEps = 1e-6;
    // Slack when checking that the greedy drawing satisfies every constraint.
    constexpr double kFeasTol = 1e-7;

    // ── Linear expressions ────────────────────────────────────────────────────
    //
    // Σ val[k] * column(idx[k]) + c, with each column at most once (HiGHS
    // refuses repeated indices in a row).
    struct Lin {
        std::vector<int> idx;
        std::vector<double> val;
        double c = 0.0;

        Lin& add(int col, double coef) {
            for (size_t k = 0; k < idx.size(); ++k)
                if (idx[k] == col) { val[k] += coef; return *this; }
            idx.push_back(col);
            val.push_back(coef);
            return *this;
        }
        Lin& add(const Lin& other, double factor) {
            for (size_t k = 0; k < other.idx.size(); ++k) add(other.idx[k], other.val[k] * factor);
            c += other.c * factor;
            return *this;
        }
        Lin& constant(double v) { c += v; return *this; }

        double eval(const std::vector<double>& x) const {
            double v = c;
            for (size_t k = 0; k < idx.size(); ++k) v += val[k] * x[idx[k]];
            return v;
        }
    };

    static Lin col(int c) { Lin l; l.add(c, 1.0); return l; }

    // ── Model pieces ──────────────────────────────────────────────────────────

    // A real box, or a dummy chain: one X for all its members.
    struct Unit {
        std::vector<Node*> members;   // a real node, or a chain from top to bottom
        bool dummy = false;
        double centre = 0.0;          // the members' mean Brandes-Köpf x
        double bk_lo = 0.0, bk_hi = 0.0; // the members' least and greatest Brandes-Köpf x
        double start = 0.0;           // the greedy's x
        double lo = 0.0, hi = 0.0;    // trust region
        int col = -1;
    };

    // One port of one layer gap (the gap below layer 'gap').
    struct PortVar {
        Node* node = nullptr;
        Hyperedge* edge = nullptr;
        bool source = true;           // a source port (on the upper layer) or a target one
        int index = 0;                // position in its node's port vector
        int unit = -1;
        int gap = -1;                 // index in gaps_
        int order = -1;               // its edge's index in the gap's outgoing_edges (0 = topmost bar)
        double start = 0.0;           // the greedy's x (or evenly spaced, where the greedy breaks the side's margins)
        double greedy_x = 0.0;        // the greedy's x, always
        double lo = 0.0, hi = 0.0;    // where it can be at all
        double spacing = std::numeric_limits<double>::infinity(); // its box side's even spacing (w / (k + 1)); none for a dummy
        int col = -1;                 // its own column, or its chain's X
    };

    // One side of a real box: its ports in order.
    struct BoxSide {
        std::vector<int> ports;
        double delta = 0.0;           // least gap between neighbouring ports
        double margin = 0.0;          // least distance from a port to the box's edge
        double symmetry = 0.0;        // weight of its uneven spacing (see keepGreedySymmetry)
    };

    struct RealBox {
        Node* node = nullptr;
        int unit = -1;
        double width = 0.0;
        BoxSide top, bottom;          // target ports, source ports
    };

    // The ports of one hyperedge in one layer gap.
    struct EdgePorts {
        int order = 0;
        std::vector<int> sources, targets;
    };

    // a: upper port, b: lower port; s: least separation, S: comfortable one (>= s).
    struct OverlapPair { int a, b; double s, S; };
    // a: source port, b: target port; wish: see collectPairs. keep: an only child
    // under its only parent (see collectPairs), lined up by the greedy: it stays.
    struct JogPair { int a, b; int wish = -1; bool keep = false; };
    // Two mirrored lines of a fan: its ports i and k-1-i on the box, and the
    // ports they lead to across the gap; greedy_*: that line is aligned in
    // the greedy drawing (an alignment the greedy chose is always allowed).
    // free: one of the two partners is held by a line from another box that is
    // not a fan (findFan's "held"): the pair may be aligned on one side only,
    // and its jogs are asked to be mirror images only while neither is aligned.
    struct FanPair { int own_i, across_i, own_j, across_j; bool greedy_i = false, greedy_j = false; bool free = false; };
    // The single port of a lone root or leaf, and the leftmost and rightmost of
    // its hyperedge's ends across.
    struct Terminal { int port, first, last; };

    // ============================================================================
    // PortModel
    //
    // Collects every unit, port and pair of the drawing once; then measures
    // drawings with the model's terms, builds the model and writes a solution
    // back.
    // ============================================================================
    class PortModel {
    public:
        PortModel(const std::map<int, LayerData>& layers,
            const std::unordered_map<Node*, NodeLayout>& node_layout,
            const std::unordered_map<Node*, double>& bk_x,
            double block_sep)
            : layers_(layers), block_sep_(block_sep)
        {
            for (const auto& [layer, data] : layers_)
                for (const auto& n : data.nodes) {
                    auto it = bk_x.find(n.get());
                    bk_[n.get()] = it != bk_x.end() ? it->second : node_layout.at(n.get()).x;
                }
            collectUnits(node_layout);
            collectPorts(node_layout);
            widenBoxesToTheirLines();
            widenChainsToTheirEnds();
            collectPairs();
            collectFans();
            keepGreedySymmetry();
        }

        bool empty() const { return ports_.empty(); }

        LayoutTerms measure(const std::unordered_map<Node*, NodeLayout>& nl) const;
        mip::Model build(int& binaries);
        void write(const std::vector<double>& x, std::unordered_map<Node*, NodeLayout>& nl) const;
        int relaxFreeChains(std::unordered_map<Node*, NodeLayout>& nl) const;

    private:
        const std::map<int, LayerData>& layers_;
        double block_sep_;
        std::unordered_map<Node*, double> bk_;

        std::vector<Unit> units_;
        std::unordered_map<Node*, int> unit_of_;
        std::vector<PortVar> ports_;
        std::vector<RealBox> boxes_;
        std::vector<std::vector<EdgePorts>> gaps_;   // per layer gap, per edge (by order)
        std::vector<int> gap_layer_;                 // the upper layer of every gap
        std::vector<OverlapPair> overlaps_;
        std::vector<JogPair> jogs_;
        std::vector<Terminal> terminals_;
        std::vector<JogPair> near_pairs_;            // source/target pairs of multi-port hyperedges
        std::vector<Terminal> forks_;                // a dummy stem and the fork's two extremes
        std::unordered_set<int> stems_;              // every fork's stem port
        double near_ = 0.0;                          // τ: closer than this and not aligned, a near-miss
        int wishes_ = 0;                             // distinct alignments worth having (see collectPairs)
        std::vector<FanPair> fan_pairs_;             // see collectFans
        std::unordered_map<int, int> fan_of_across_; // an across port of a fan (side i) -> its FanPair
        std::unordered_map<int, int> fan_mirror_of_across_; // the same, for the j side

        // Least distance between the centres of two neighbours of a layer.
        // Two dummies are lines, not boxes: their own widths (and at least
        // MIN_VERTICAL_SEP) keep them apart, not the whole block separation.
        double layerSep(Node* a, Node* b) const {
            const double half_widths = (a->getWidth() + b->getWidth()) / 2.0;
            if (a->isDummy() && b->isDummy()) return std::max(half_widths, MIN_VERTICAL_SEP);
            return half_widths + block_sep_;
        }

        void collectUnits(const std::unordered_map<Node*, NodeLayout>& nl);
        void collectPorts(const std::unordered_map<Node*, NodeLayout>& nl);
        void widenBoxesToTheirLines();
        void widenChainsToTheirEnds();
        void collectPairs();
        void collectFans();
        void keepGreedySymmetry();

        double portX(const std::unordered_map<Node*, NodeLayout>& nl, int p) const {
            const PortVar& v = ports_[p];
            const NodeLayout& l = nl.at(v.node);
            return (v.source ? l.source_ports : l.target_ports)[v.index].x;
        }
        int countCrossings(const std::unordered_map<Node*, NodeLayout>& nl) const;

        // The state of a chain end, as resolveChainEnd sorts it (its Kinds
        // grouped): aligned or wanting to align, in conflict, or neither.
        enum class EndState { Aligned, Centre, Conflict, None };
        EndState chainEndState(const std::unordered_map<Node*, NodeLayout>& nl, int port,
            const std::vector<std::vector<int>>& overlaps_of_port) const;
    };

    // ── Units ─────────────────────────────────────────────────────────────────
    //
    // A dummy chain is a maximal run of dummies linked one to one (see
    // findDummyChains in portAssignment/chains.cpp): layers are visited top-down, so
    // the first member of a chain met is its top.
    static bool isChainLink(Node* a, Node* b) {
        if (!a->isDummy() || !b->isDummy()) return false;
        auto a_children = a->getChildren();
        if (a_children.size() != 1 || a_children[0].get() != b) return false;
        auto b_parents = b->getParents();
        if (b_parents.size() != 1 || b_parents[0].get() != a) return false;
        return true;
    }

    void PortModel::collectUnits(const std::unordered_map<Node*, NodeLayout>& nl) {
        for (const auto& [layer, data] : layers_) {
            for (const auto& node_ptr : data.nodes) {
                Node* n = node_ptr.get();
                if (unit_of_.count(n)) continue;
                Unit u;
                u.dummy = n->isDummy();
                Node* current = n;
                while (true) {
                    u.members.push_back(current);
                    if (!u.dummy) break;
                    auto children = current->getChildren();
                    if (children.size() != 1 || !isChainLink(current, children[0].get())) break;
                    current = children[0].get();
                }

                // The greedy may bend a chain once (repositionChain); the start
                // is then the x most of its members have.
                double best_x = nl.at(u.members.front()).x;
                int best_count = 0;
                double sum_bk = 0.0;
                u.bk_lo = std::numeric_limits<double>::max();
                u.bk_hi = std::numeric_limits<double>::lowest();
                for (Node* m : u.members) {
                    sum_bk += bk_.at(m);
                    u.bk_lo = std::min(u.bk_lo, bk_.at(m));
                    u.bk_hi = std::max(u.bk_hi, bk_.at(m));
                    const double x = nl.at(m).x;
                    int count = 0;
                    for (Node* o : u.members) if (std::abs(nl.at(o).x - x) < kEps) ++count;
                    if (count > best_count) { best_count = count; best_x = x; }
                }
                u.centre = sum_bk / static_cast<double>(u.members.size());
                u.start = best_x;
                // Brandes-Köpf draws a chain straight (bk_lo == bk_hi); the
                // greedy may have moved or bent it, so the range is widened to
                // contain its start.
                u.lo = std::min(u.bk_lo - block_sep_, u.start);
                u.hi = std::max(u.bk_hi + block_sep_, u.start);

                const int idx = static_cast<int>(units_.size());
                for (Node* m : u.members) unit_of_[m] = idx;
                units_.push_back(std::move(u));
            }
        }
    }

    // ── Ports ─────────────────────────────────────────────────────────────────
    void PortModel::collectPorts(const std::unordered_map<Node*, NodeLayout>& nl) {
        std::unordered_map<Node*, int> box_of;
        auto boxFor = [&](Node* n) -> RealBox& {
            auto [it, inserted] = box_of.emplace(n, static_cast<int>(boxes_.size()));
            if (inserted) {
                RealBox b;
                b.node = n;
                b.unit = unit_of_.at(n);
                b.width = n->getWidth();
                boxes_.push_back(b);
            }
            return boxes_[it->second];
        };

        for (const auto& [layer, data] : layers_) {
            auto next = layers_.find(layer + 1);
            if (next == layers_.end() || data.outgoing_edges.empty()) continue;

            const int gap = static_cast<int>(gaps_.size());
            gap_layer_.push_back(layer);
            gaps_.emplace_back(data.outgoing_edges.size());
            std::unordered_map<Hyperedge*, int> order;
            for (int i = 0; i < static_cast<int>(data.outgoing_edges.size()); ++i) {
                order[data.outgoing_edges[i].get()] = i;
                gaps_[gap][i].order = i;
            }

            auto addSide = [&](const LayerData& side_layer, bool source) {
                for (const auto& node_ptr : side_layer.nodes) {
                    Node* n = node_ptr.get();
                    const NodeLayout& l = nl.at(n);
                    const std::vector<Port>& vec = source ? l.source_ports : l.target_ports;
                    if (vec.empty()) continue;
                    const Unit& u = units_[unit_of_.at(n)];
                    const double w = n->getWidth();
                    const int k = static_cast<int>(vec.size());

                    BoxSide* side = nullptr;
                    if (!n->isDummy()) {
                        RealBox& box = boxFor(n);
                        side = source ? &box.bottom : &box.top;
                    }
                    for (int i = 0; i < k; ++i) {
                        PortVar v;
                        v.node = n;
                        v.edge = vec[i].edge;
                        v.source = source;
                        v.index = i;
                        v.unit = unit_of_.at(n);
                        v.gap = gap;
                        auto it = order.find(vec[i].edge);
                        v.order = it != order.end() ? it->second : -1;
                        v.start = vec[i].x;
                        v.greedy_x = vec[i].x;
                        if (n->isDummy()) {
                            v.lo = u.lo;
                            v.hi = u.hi;
                        }
                        else {
                            v.lo = u.lo - w / 2.0;
                            v.hi = u.hi + w / 2.0;
                            v.spacing = w / (k + 1);
                        }
                        const int id = static_cast<int>(ports_.size());
                        ports_.push_back(v);
                        if (side) side->ports.push_back(id);
                        if (v.order >= 0) {
                            auto& ep = gaps_[gap][v.order];
                            (source ? ep.sources : ep.targets).push_back(id);
                        }
                    }
                }
            };
            addSide(data, true);
            addSide(next->second, false);
        }

        // Margins and least gaps, per box and per side: with k ports on a side
        // its even spacing is w / (k + 1), and its ports keep at least half of
        // it, w / (2(k + 1)), from the box's corners and three quarters from each
        // other, never less than MIN_PORT_SPACING (which every box has room for).
        //
        // Where the greedy drawing breaks that rule, the side's ports start
        // evenly spaced instead (as arrangeSymmetrically puts them), so that
        // the start stays a valid point of the model.
        for (RealBox& box : boxes_) {
            const double x = nl.at(box.node).x;
            const double half = box.width / 2.0;
            for (BoxSide* side : { &box.top, &box.bottom }) {
                const int k = static_cast<int>(side->ports.size());
                const double spacing = box.width / (k + 1);
                side->margin = spacing / 2.0;
                side->symmetry = W_SYMMETRY;
                side->delta = std::max(spacing * 0.75, std::min(spacing, MIN_PORT_SPACING));

                bool kept = true;
                for (int i = 0; i < k; ++i) {
                    const double px = ports_[side->ports[i]].start;
                    if (px - (x - half) < side->margin - kEps || (x + half) - px < side->margin - kEps) kept = false;
                    if (i + 1 < k && ports_[side->ports[i + 1]].start - px < side->delta - kEps) kept = false;
                }
                if (!kept)
                    for (int i = 0; i < k; ++i) ports_[side->ports[i]].start = x - half + spacing * (i + 1);

                for (int p : side->ports) {
                    ports_[p].lo += side->margin;
                    ports_[p].hi -= side->margin;
                }
            }
        }
    }

    // ── Boxes reach where their lines are straightest ─────────────────────────
    //
    // A box's trust region (Brandes-Köpf's x ± block_sep, widened to its greedy
    // x) keeps it near the place Brandes-Köpf balanced among its neighbours.
    // But it may leave out the place where the box sits best among the lines it
    // draws: there it could line up a port only by spacing its ports unevenly,
    // or by standing off their middle (a box one block separation from
    // Brandes-Köpf, whose middle port lines up under its parent if it moved 5 px
    // further, bends its ports instead).
    //
    // So the range also reaches the x that makes the box's lines, with its
    // ports evenly spaced, straightest in all: each port of the box at its
    // even-spacing offset o from the box's centre, and the port p across each
    // of its lines (in the greedy drawing) asks for the box at p - o; the
    // median of those minimises the summed horizontal length of the lines.
    // (Reaching each single line's p - o as well was tried: a box then follows
    // one line while another, whose box cannot follow, leaves it off centre.)
    // Layer order and separations still decide where the box can actually go.
    void PortModel::widenBoxesToTheirLines() {
        for (const RealBox& box : boxes_) {
            const double half = box.width / 2.0;
            std::vector<double> wanted;
            for (const BoxSide* side : { &box.top, &box.bottom }) {
                const int k = static_cast<int>(side->ports.size());
                for (int i = 0; i < k; ++i) {
                    const PortVar& v = ports_[side->ports[i]];
                    if (v.order < 0) continue;
                    const double offset = -half + box.width * (i + 1) / (k + 1);
                    const EdgePorts& ep = gaps_[v.gap][v.order];
                    for (int q : v.source ? ep.targets : ep.sources)
                        if (ports_[q].unit != v.unit) wanted.push_back(ports_[q].start - offset);
                }
            }
            if (wanted.empty()) continue;
            std::sort(wanted.begin(), wanted.end());
            const size_t n = wanted.size();
            const double median = (wanted[(n - 1) / 2] + wanted[n / 2]) / 2.0;

            Unit& u = units_[box.unit];
            if (median >= u.lo && median <= u.hi) continue;
            u.lo = std::min(u.lo, median);
            u.hi = std::max(u.hi, median);
            for (const BoxSide* side : { &box.top, &box.bottom })
                for (int p : side->ports) {
                    ports_[p].lo = u.lo - half + side->margin;
                    ports_[p].hi = u.hi + half - side->margin;
                }
        }
    }

    // ── Chains reach their own ends ───────────────────────────────────────────
    //
    // A chain's trust region (Brandes-Köpf's x ± block_sep, widened to its
    // greedy x) may leave out the ports its line should run on into: the
    // greedy may already have moved the chain a block separation away from
    // Brandes-Köpf, and the port across one of its ends lies further still.
    // Then lining the chain up with its own hyperedge could never even be
    // considered. So the range also reaches the greedy x of a port across
    // either end that lies within one block separation of it (one further
    // away is not the chain's to reach: widening that far would only let it
    // drift). Layer order and separations still decide what is feasible.
    void PortModel::widenChainsToTheirEnds() {
        std::vector<std::pair<double, double>> range(units_.size());
        for (size_t i = 0; i < units_.size(); ++i) range[i] = { units_[i].lo, units_[i].hi };
        for (const PortVar& v : ports_) {
            if (!v.node->isDummy() || v.order < 0) continue;
            Unit& u = units_[v.unit];
            const auto [lo, hi] = range[v.unit];
            const EdgePorts& ep = gaps_[v.gap][v.order];
            for (int q : v.source ? ep.targets : ep.sources) {
                if (ports_[q].unit == v.unit) continue;
                const double qx = ports_[q].start;
                if (qx < lo && lo - qx <= block_sep_) u.lo = std::min(u.lo, qx);
                if (qx > hi && qx - hi <= block_sep_) u.hi = std::max(u.hi, qx);
            }
        }
        for (PortVar& v : ports_)
            if (v.node->isDummy()) { v.lo = units_[v.unit].lo; v.hi = units_[v.unit].hi; }
    }

    // ── Pairs ─────────────────────────────────────────────────────────────────
    //
    // Only pairs that can come within reach of each other, given every port's
    // [lo, hi], are kept: the others could never overlap nor be aligned.
    void PortModel::collectPairs() {
        near_ = 0.5 * block_sep_;

        // Every box's number of target ports and of source ports.
        std::unordered_map<const Node*, std::pair<size_t, size_t>> port_count;
        for (const RealBox& box : boxes_) port_count[box.node] = { box.top.ports.size(), box.bottom.ports.size() };

        // The two end ports of every dummy chain: its top member's target
        // port and its bottom member's source port.
        std::unordered_map<int, std::pair<int, int>> chain_ends; // unit -> (top, bottom)
        for (int p = 0; p < static_cast<int>(ports_.size()); ++p) {
            const PortVar& v = ports_[p];
            if (!v.node->isDummy()) continue;
            const Unit& u = units_[v.unit];
            auto [it, inserted] = chain_ends.emplace(v.unit, std::make_pair(-1, -1));
            if (!v.source && v.node == u.members.front()) it->second.first = p;
            if (v.source && v.node == u.members.back()) it->second.second = p;
        }
        // The span, in the greedy drawing, of the ports across a chain end.
        auto spanAcross = [&](int end, double& lo, double& hi) {
            lo = std::numeric_limits<double>::max();
            hi = std::numeric_limits<double>::lowest();
            if (end < 0 || ports_[end].order < 0) return false;
            const EdgePorts& ep = gaps_[ports_[end].gap][ports_[end].order];
            for (int q : ports_[end].source ? ep.targets : ep.sources) {
                lo = std::min(lo, ports_[q].start);
                hi = std::max(hi, ports_[q].start);
            }
            return lo <= hi;
        };

        // ── What every dummy chain is after ────────────────────────────────
        //
        // A chain joins the ports above its top end (the upper span, from the
        // leftmost to the rightmost of them in the greedy drawing) to the ports
        // below its bottom end (the lower span).
        //
        // When the two spans meet, the chain can come out of the middle of a
        // fork: an end that is the only port of its hyperedge on its side of
        // the gap, with two or more across. Each such end offers a middle (of
        // the fork's extremes or, out of the chain's reach, the fork's median:
        // its middle port, or halfway between the two central ones). The
        // chain takes one, the nearer to where the greedy left it. Its line is
        // then a stem, which is preferred to lining the chain up with a port:
        // its other end only keeps a wish if that removes a real jog (a
        // one-source one-target hyperedge).
        //
        // When they do not meet, the connection runs sideways from one group
        // to the other and a stem in the middle of a fork would look odd: the
        // chain lines up with a port instead, and of several the outer one,
        // the port of the group nearest to the other span.
        struct ChainPlan {
            int stem = -1;      // the end centred under its fork, if any
            bool meet = false;  // the upper and the lower span intersect
            bool has_top = false, has_bottom = false;
            double top_lo = 0, top_hi = 0, bottom_lo = 0, bottom_hi = 0;
        };
        std::unordered_map<int, ChainPlan> plans;
        for (const auto& [unit, ends] : chain_ends) {
            ChainPlan plan;
            plan.has_top = spanAcross(ends.first, plan.top_lo, plan.top_hi);
            plan.has_bottom = spanAcross(ends.second, plan.bottom_lo, plan.bottom_hi);
            plan.meet = plan.has_top && plan.has_bottom
                && !(plan.top_hi < plan.bottom_lo - kEps || plan.bottom_hi < plan.top_lo - kEps);
            if (plan.meet) {
                Terminal best{ -1, -1, -1 };
                double best_off = std::numeric_limits<double>::max();
                for (const int end : { ends.first, ends.second }) {
                    const PortVar& s = ports_[end];
                    const EdgePorts& ep = gaps_[s.gap][s.order];
                    const std::vector<int>& own = s.source ? ep.sources : ep.targets;
                    const std::vector<int>& across = s.source ? ep.targets : ep.sources;
                    if (own.size() != 1 || across.size() < 2) continue;
                    // Every side lists its ports in layer order.
                    auto middle = [&](int f, int l) { return (ports_[f].start + ports_[l].start) / 2.0; };
                    auto reachable = [&](int f, int l) { return middle(f, l) >= s.lo - kEps && middle(f, l) <= s.hi + kEps; };
                    const int c1 = across[(across.size() - 1) / 2], c2 = across[across.size() / 2];
                    int first, last;
                    if (reachable(across.front(), across.back())) { first = across.front(); last = across.back(); }
                    else if (reachable(c1, c2)) { first = c1; last = c2; }
                    else continue;
                    const double off = std::abs(s.start - middle(first, last));
                    if (off < best_off) { best_off = off; best = { end, first, last }; }
                }
                if (best.port >= 0) {
                    plan.stem = best.port;
                    stems_.insert(best.port);
                    forks_.push_back(best);
                }
            }
            plans.emplace(unit, plan);
        }
        // How alone a port stands on its box side (in the greedy drawing): its
        // distance to the nearest other port of that side, infinite when it
        // is the side's only port (a dummy's port always is).
        std::unordered_map<int, double> isolation;
        for (const RealBox& box : boxes_)
            for (const BoxSide* side : { &box.top, &box.bottom }) {
                const int k = static_cast<int>(side->ports.size());
                for (int i = 0; i < k; ++i) {
                    double d = std::numeric_limits<double>::infinity();
                    const double px = ports_[side->ports[i]].start;
                    if (i > 0) d = std::min(d, px - ports_[side->ports[i - 1]].start);
                    if (i + 1 < k) d = std::min(d, ports_[side->ports[i + 1]].start - px);
                    isolation[side->ports[i]] = d;
                }
            }
        auto isolationOf = [&](int q) {
            auto it = isolation.find(q);
            return it != isolation.end() ? it->second : std::numeric_limits<double>::infinity();
        };

        // The port a chain end lines up with when the chain's spans do not
        // meet, among those within its reach: the one standing most alone on
        // its box side (lining up with it adds no line to a crowded side, so
        // the drawing stays easier to read); on a tie, the outer one (nearest
        // to the other span); then the nearest to the chain. -1: any.
        std::unordered_map<int, int> outer_of_end;
        auto outerPort = [&](int end) {
            auto cached = outer_of_end.find(end);
            if (cached != outer_of_end.end()) return cached->second;
            const PortVar& s = ports_[end];
            const ChainPlan& plan = plans.at(s.unit);
            const bool top = !s.source;
            int best = -1;
            if (top ? plan.has_bottom : plan.has_top) {
                const double lo = top ? plan.bottom_lo : plan.top_lo, hi = top ? plan.bottom_hi : plan.top_hi;
                const EdgePorts& ep = gaps_[s.gap][s.order];
                double best_iso = -1.0, best_d = std::numeric_limits<double>::max(), best_own = best_d;
                for (int q : s.source ? ep.targets : ep.sources) {
                    const PortVar& v = ports_[q];
                    if (v.unit == s.unit || v.lo > s.hi || s.lo > v.hi) continue;
                    const double iso = isolationOf(q);
                    const double d = std::max({ 0.0, lo - v.start, v.start - hi });
                    const double own = std::abs(v.start - s.start);
                    const bool same_iso = (std::isinf(iso) && std::isinf(best_iso)) || std::abs(iso - best_iso) < kEps;
                    const bool better = best < 0 || (!same_iso && iso > best_iso)
                        || (same_iso && (d < best_d - kEps || (d < best_d + kEps && own < best_own)));
                    if (better) { best = q; best_iso = iso; best_d = d; best_own = own; }
                }
            }
            outer_of_end[end] = best;
            return best;
        };

        std::unordered_set<int> slotted; // ports kept on a centred slot (see below)
        for (const auto& gap : gaps_) {
            std::vector<int> upper, lower;
            for (const EdgePorts& ep : gap) {
                upper.insert(upper.end(), ep.sources.begin(), ep.sources.end());
                lower.insert(lower.end(), ep.targets.begin(), ep.targets.end());

                // ── Shared extremes ─────────────────────────────────────────
                //
                // As reduceHorizontalJogs (b): a source and a target that are
                // both the hyperedge's leftmost (or both its rightmost) node, at
                // one x in the greedy drawing, want their ports lined up: it
                // straightens the end of the hyperedge.
                std::vector<std::pair<int, int>> extremes;
                {
                    auto nodeX = [&](int p) { return units_[ports_[p].unit].start; };
                    for (const bool left : { true, false }) {
                        double best = left ? std::numeric_limits<double>::max() : std::numeric_limits<double>::lowest();
                        for (const auto* list : { &ep.sources, &ep.targets })
                            for (int p : *list) best = left ? std::min(best, nodeX(p)) : std::max(best, nodeX(p));
                        std::vector<int> at_s, at_t;
                        for (int p : ep.sources) if (std::abs(nodeX(p) - best) < kEps) at_s.push_back(p);
                        for (int p : ep.targets) if (std::abs(nodeX(p) - best) < kEps) at_t.push_back(p);
                        if (at_s.size() == 1 && at_t.size() == 1) extremes.push_back({ at_s[0], at_t[0] });
                    }
                }

                // ── The greedy's centred pattern ────────────────────────────
                //
                // As centerSingleHyperedgeTerminalNodes places terminal boxes (and
                // as Brandes-Köpf often draws them): set aside the ends lined up
                // across in the greedy drawing; if one side has fewer ends left (k)
                // than the other (n), and they stand exactly on the other side's
                // centred slots (n - k even: under its k middle ends; odd: at its
                // k middle midpoints), that pattern is the greedy's. Those ends then
                // get no wish pulling them elsewhere (a chain end lining up, a
                // shared extreme), and each is kept on its slot if the other side
                // moves (a Terminal: slot = (first + last) / 2).
                std::unordered_set<int> centred;
                {
                    auto gx = [&](int p) { return ports_[p].greedy_x; };
                    auto byX = [&](int a, int b) { return gx(a) < gx(b); };
                    std::vector<int> ups = ep.sources, downs = ep.targets;
                    std::sort(ups.begin(), ups.end(), byX);
                    std::sort(downs.begin(), downs.end(), byX);
                    std::vector<char> up_done(ups.size(), 0), down_done(downs.size(), 0);
                    for (size_t i = 0; i < ups.size(); ++i)
                        for (size_t j = 0; j < downs.size(); ++j)
                            if (!up_done[i] && !down_done[j] && std::abs(gx(ups[i]) - gx(downs[j])) < kEps)
                                up_done[i] = down_done[j] = 1;
                    std::vector<int> U, D;
                    for (size_t i = 0; i < ups.size(); ++i) if (!up_done[i]) U.push_back(ups[i]);
                    for (size_t j = 0; j < downs.size(); ++j) if (!down_done[j]) D.push_back(downs[j]);
                    if (!U.empty() && !D.empty() && U.size() != D.size()) {
                        const std::vector<int>& small = U.size() < D.size() ? U : D;
                        const std::vector<int>& large = U.size() < D.size() ? D : U;
                        const size_t k = small.size(), n = large.size();
                        std::vector<std::pair<int, int>> slots(k); // (first, last): the slot is their middle
                        const size_t start = (n - k) % 2 == 0 ? (n - k) / 2 : (n - 1 - k) / 2;
                        for (size_t i = 0; i < k; ++i)
                            slots[i] = (n - k) % 2 == 0 ? std::make_pair(large[start + i], large[start + i])
                                                        : std::make_pair(large[start + i], large[start + i + 1]);
                        bool on_slots = true;
                        for (size_t i = 0; i < k && on_slots; ++i)
                            on_slots = std::abs(gx(small[i]) - (gx(slots[i].first) + gx(slots[i].second)) / 2.0) < kEps;
                        if (on_slots)
                            for (size_t i = 0; i < k; ++i) {
                                centred.insert(small[i]);
                                slotted.insert(small[i]);
                                terminals_.push_back({ small[i], slots[i].first, slots[i].second });
                            }
                    }
                }

                // ── Jogs and near-misses ────────────────────────────────────
                //
                // Alignments worth having, as the greedy seeks them (each one
                // a "wish", rewarded W_JOG when met):
                //   - one source and one target: aligned, the bar disappears;
                //   - a dummy chain's end with its hyperedge's ports across: the
                //     chain runs on into that port as one line (resolveChainEnd).
                //     One wish per chain end, whichever port it lines up with (at
                //     most one can be); only the outer port when the chain's
                //     spans do not meet; none when the chain is a stem (above);
                //   - a shared extreme (above);
                //   - any pair the greedy drawing has aligned: what the greedy
                //     chose to line up is kept worth lining up.
                // Any other pair of a multi-port hyperedge keeps its bar whatever
                // is aligned, so it only has to avoid near-misses.
                const bool single = ep.sources.size() == 1 && ep.targets.size() == 1;
                // An only child under its only parent: a binary hyperedge between
                // two boxes, the only source port of the upper one and the only
                // target port of the lower one. When the greedy lines them up, the
                // line is kept straight whatever else the model would gain (a fan,
                // a box's symmetry): breaking it adds a jog where the drawing
                // plainly has none to need.
                auto onlyChild = [&](int a, int b) {
                    const PortVar& pa = ports_[a];
                    const PortVar& pb = ports_[b];
                    if (!single || pa.node->isDummy() || pb.node->isDummy()) return false;
                    if (std::abs(pa.greedy_x - pb.greedy_x) >= kEps) return false;
                    return port_count.at(pa.node).second == 1 && port_count.at(pb.node).first == 1;
                };
                std::unordered_map<int, int> wish_of_end; // chain end port -> wish
                for (int a : ep.sources)
                    for (int b : ep.targets) {
                        const PortVar& pa = ports_[a];
                        const PortVar& pb = ports_[b];
                        if (pa.unit == pb.unit) continue; // a chain link: always straight
                        const bool reach = !(pa.lo > pb.hi || pb.lo > pa.hi);

                        int end = -1, other = -1;
                        if (pa.node->isDummy()) { end = a; other = b; }
                        else if (pb.node->isDummy()) { end = b; other = a; }
                        bool end_wish = false;
                        if (end >= 0 && !single) {
                            const ChainPlan& plan = plans.at(ports_[end].unit);
                            if (plan.stem >= 0) end_wish = false; // a stem: centred, not lined up
                            else if (!plan.meet) { const int outer = outerPort(end); end_wish = outer < 0 || outer == other; }
                            else end_wish = true;
                        }
                        bool extreme = std::find(extremes.begin(), extremes.end(), std::make_pair(a, b)) != extremes.end();
                        const bool greedy_aligned = std::abs(pa.start - pb.start) < kEps;
                        // An end of the greedy's centred pattern (above) is not
                        // pulled away from its slot by a wish.
                        if (centred.count(a) || centred.count(b)) end_wish = extreme = false;

                        if (single || end_wish || extreme || greedy_aligned) {
                            if (!reach) {
                                // Cannot be aligned, but can still be a near-miss.
                                if (!(pa.lo > pb.hi + near_ || pb.lo > pa.hi + near_)) near_pairs_.push_back({ a, b });
                                continue;
                            }
                            int wish;
                            if (end_wish) {
                                auto [it, inserted] = wish_of_end.emplace(end, wishes_);
                                if (inserted) ++wishes_;
                                wish = it->second;
                            }
                            else wish = wishes_++;
                            jogs_.push_back({ a, b, wish, onlyChild(a, b) });
                        }
                        else {
                            if (pa.lo > pb.hi + near_ || pb.lo > pa.hi + near_) continue;
                            near_pairs_.push_back({ a, b });
                        }
                    }
            }
            for (int a : upper)
                for (int b : lower) {
                    const PortVar& pa = ports_[a];
                    const PortVar& pb = ports_[b];
                    if (pa.order <= pb.order || pa.unit == pb.unit) continue;
                    // A crowded box cannot give more than its spacing.
                    const double s = std::min({ MIN_VERTICAL_SEP, pa.spacing, pb.spacing });
                    const double S = std::max(s, std::min({ kComfortableSep, pa.spacing, pb.spacing }));
                    if (pa.lo >= pb.hi + S || pb.lo >= pa.hi + S) continue;
                    overlaps_.push_back({ a, b, s, S });
                }
        }

        // Lone roots and leaves, as centerSingleHyperedgeTerminalNodes picks
        // them: a root whose only port is the single source of its hyperedge,
        // a leaf whose only port is its hyperedge's single target. A gap's
        // port lists follow the layers' order, so its ends across are known.
        for (const RealBox& box : boxes_) {
            if (box.top.ports.size() + box.bottom.ports.size() != 1) continue;
            const int p = box.top.ports.empty() ? box.bottom.ports[0] : box.top.ports[0];
            const PortVar& v = ports_[p];
            if (v.order < 0) continue;
            if (slotted.count(p)) continue; // already kept on its centred slot
            const EdgePorts& ep = gaps_[v.gap][v.order];
            const bool root = v.source && box.node->getParents().empty() && ep.sources.size() == 1;
            const bool leaf = !v.source && box.node->getChildren().empty() && ep.targets.size() == 1;
            if (!root && !leaf) continue;
            // With a single end across, its middle is that end: being under it
            // is an alignment, which the jog term already counts.
            const std::vector<int>& across = root ? ep.targets : ep.sources;
            if (across.size() < 2) continue;
            // When the greedy already lined it up with one of those ends, that
            // alignment is the drawing's (a root right over its leftmost child
            // reads well): it is not pulled to the middle, and keeping the
            // alignment is what the jog term rewards.
            bool aligned_by_greedy = false;
            for (int q : across)
                if (std::abs(ports_[q].greedy_x - v.greedy_x) < kEps) aligned_by_greedy = true;
            if (aligned_by_greedy) continue;
            terminals_.push_back({ p, across.front(), across.back() });
        }
    }

    // ── Fans ──────────────────────────────────────────────────────────────────
    //
    // A fan is a side of a real box with two or more ports, each the single
    // source (or the single target) of a one-to-one hyperedge leading to a
    // different node across the gap. Those nodes must visibly belong to the
    // box: consecutive in their layer, and the box's centre within the span
    // of their centres (in the greedy drawing), so that the fan opens on both
    // sides of it; and its span must not overlap that of another fan of the
    // gap facing the same way. Same rule as findFan in portAssignment/postprocessing.cpp.
    // Brandes-Köpf draws such a fan as a mirror image; lining
    // up only some of its lines makes it lopsided. So, with its ports numbered
    // 0..k-1 from the left, port i may only be aligned if port k-1-i is too
    // (the middle port of an odd fan is free), unless the greedy drawing
    // already had it aligned: the greedy follows Brandes-Köpf, which draws
    // fans well, so its alignments are trusted (never forced, never counted
    // as breaking the fan). Pairs the greedy aligned neither line of should
    // have mirror-image jogs (W_FAN). Fans going down (bottom side) and up
    // (top side).
    void PortModel::collectFans() {
        std::unordered_map<Node*, int> position;
        for (const auto& [layer, data] : layers_)
            for (int i = 0; i < static_cast<int>(data.nodes.size()); ++i) position[data.nodes[i].get()] = i;
        // Every candidate first; the ones whose span overlaps another's (same
        // gap, same direction) are dropped below.
        // 'inside': the box stands within its partners' span (a fan); the
        // others still fan out and compete for the same room.
        struct Candidate { const BoxSide* side; std::vector<int> across; int gap; bool bottom; double lo, hi; bool inside; };
        std::vector<Candidate> candidates;

        for (const RealBox& box : boxes_) {
            const double x = units_[box.unit].start;
            for (const BoxSide* side : { &box.bottom, &box.top }) {
                const int k = static_cast<int>(side->ports.size());
                if (k < 2) continue;
                std::vector<int> across(k, -1);
                bool fan = true;
                std::unordered_set<Node*> partners;
                int lo_pos = std::numeric_limits<int>::max(), hi_pos = std::numeric_limits<int>::lowest();
                double lo_x = std::numeric_limits<double>::max(), hi_x = std::numeric_limits<double>::lowest();
                for (int i = 0; i < k && fan; ++i) {
                    const PortVar& v = ports_[side->ports[i]];
                    if (v.order < 0) { fan = false; break; }
                    const EdgePorts& ep = gaps_[v.gap][v.order];
                    if (ep.sources.size() != 1 || ep.targets.size() != 1) { fan = false; break; }
                    const int q = v.source ? ep.targets[0] : ep.sources[0];
                    Node* partner = ports_[q].node;
                    if (!partners.insert(partner).second) { fan = false; break; }
                    across[i] = q;
                    lo_pos = std::min(lo_pos, position.at(partner));
                    hi_pos = std::max(hi_pos, position.at(partner));
                    lo_x = std::min(lo_x, units_[ports_[q].unit].start);
                    hi_x = std::max(hi_x, units_[ports_[q].unit].start);
                }
                if (!fan || hi_pos - lo_pos + 1 != k) continue;
                const bool inside = x >= lo_x - kEps && x <= hi_x + kEps;
                candidates.push_back({ side, across, ports_[side->ports[0]].gap, side == &box.bottom, lo_x, hi_x, inside });
            }
        }

        // Two fans of one gap facing the same way whose spans overlap (not just
        // touch) and that share two or more partners cannot both be mirror
        // images: neither is a fan (a ladder). Same rule as findFan in
        // portAssignment/postprocessing.cpp.
        // The box sides that are fans themselves (inside their partners' span).
        std::unordered_set<int> fan_side_port; // any port of such a side
        for (const Candidate& f : candidates)
            if (f.inside) fan_side_port.insert(f.side->ports.begin(), f.side->ports.end());
        // A partner (its port q across) is held when another port on its side
        // facing the box leads to a node other than the box whose line does not
        // leave a fan side, and the two could be lined up (within one block
        // separation plus half of each box's width, in the greedy drawing).
        auto held = [&](int q, int own) {
            const PortVar& v = ports_[q];
            for (int r = 0; r < static_cast<int>(ports_.size()); ++r) {
                const PortVar& w = ports_[r];
                if (r == q || w.node != v.node || w.source != v.source || w.order < 0) continue;
                const EdgePorts& ep = gaps_[w.gap][w.order];
                for (int o : w.source ? ep.targets : ep.sources) {
                    if (ports_[o].node == ports_[own].node || fan_side_port.count(o)) continue;
                    // ... and it could be lined up with that line (as findFan).
                    const double reach = block_sep_ + (ports_[o].node->getWidth() + v.node->getWidth()) / 2.0;
                    if (std::abs(ports_[o].greedy_x - w.greedy_x) <= reach) return true;
                }
            }
            return false;
        };

        for (size_t c = 0; c < candidates.size(); ++c) {
            const Candidate& f = candidates[c];
            if (!f.inside) continue;
            bool conflict = false;
            for (size_t o = 0; o < candidates.size() && !conflict; ++o) {
                const Candidate& g = candidates[o];
                if (o == c || g.gap != f.gap || g.bottom != f.bottom) continue;
                if (!(f.lo < g.hi - kEps && g.lo < f.hi - kEps)) continue;
                // ... and they share two or more partners (a ladder).
                int shared = 0;
                for (int a : f.across)
                    for (int b : g.across) shared += ports_[a].node == ports_[b].node;
                conflict = shared >= 2;
            }
            if (conflict) continue;

            const int k = static_cast<int>(f.side->ports.size());
            for (int i = 0; i < k / 2; ++i) {
                const int j = k - 1 - i;
                const int id = static_cast<int>(fan_pairs_.size());
                FanPair pair{ f.side->ports[i], f.across[i], f.side->ports[j], f.across[j] };
                pair.greedy_i = std::abs(ports_[pair.own_i].greedy_x - ports_[pair.across_i].greedy_x) < kEps;
                pair.greedy_j = std::abs(ports_[pair.own_j].greedy_x - ports_[pair.across_j].greedy_x) < kEps;
                pair.free = held(pair.across_i, pair.own_i) || held(pair.across_j, pair.own_j);
                fan_pairs_.push_back(pair);
                fan_of_across_[f.across[i]] = id;
                fan_mirror_of_across_[f.across[j]] = id;
            }
        }
    }

    // ── Symmetric sides the greedy drew ───────────────────────────────────────
    //
    // A box side whose ports the greedy spread evenly and centred on the box
    // (every second difference of box edge, ports, box edge nil), and none of
    // whose ports has a line of another hyperedge within its comfortable
    // clearance (an overlap pair closer than S in the greedy drawing): its
    // symmetry weighs W_SYMMETRY_KEPT. A side near a conflict keeps the usual
    // weight, so it can still give way.
    void PortModel::keepGreedySymmetry() {
        std::unordered_set<int> near_conflict;
        for (const OverlapPair& o : overlaps_)
            if (std::abs(ports_[o.a].greedy_x - ports_[o.b].greedy_x) < o.S - kEps) {
                near_conflict.insert(o.a);
                near_conflict.insert(o.b);
            }
        for (RealBox& box : boxes_) {
            const double x = units_[box.unit].start;
            const double half = box.width / 2.0;
            for (BoxSide* side : { &box.top, &box.bottom }) {
                const int k = static_cast<int>(side->ports.size());
                if (k == 0) continue;
                auto point = [&](int i) {
                    if (i == 0) return x - half;
                    if (i == k + 1) return x + half;
                    return ports_[side->ports[i - 1]].greedy_x;
                };
                bool symmetric = true;
                for (int i = 1; i <= k && symmetric; ++i)
                    symmetric = std::abs(point(i - 1) - 2.0 * point(i) + point(i + 1)) < 1e-3;
                for (int p : side->ports) symmetric = symmetric && !near_conflict.count(p);
                if (symmetric) side->symmetry = W_SYMMETRY_KEPT;
            }
        }
    }

    // ── Crossings ─────────────────────────────────────────────────────────────
    //
    // Vertical segments through horizontal bars, gap by gap, with the
    // renderer's rules: an edge with one source and one target on one vertical
    // line has no bar and its line runs through the whole gap; any other edge
    // has a bar spanning its ports, its source segments run from the upper
    // layer down to it and its target segments from it down to the lower
    // layer. A segment crosses another edge's bar when the bar lies within its
    // height range and its x strictly inside the bar.
    int PortModel::countCrossings(const std::unordered_map<Node*, NodeLayout>& nl) const {
        int total = 0;
        for (const auto& gap : gaps_) {
            const int n = static_cast<int>(gap.size());
            std::vector<double> lo(n), hi(n);
            std::vector<char> trivial(n, 0);
            for (int i = 0; i < n; ++i) {
                lo[i] = std::numeric_limits<double>::max();
                hi[i] = std::numeric_limits<double>::lowest();
                for (int p : gap[i].sources) { lo[i] = std::min(lo[i], portX(nl, p)); hi[i] = std::max(hi[i], portX(nl, p)); }
                for (int p : gap[i].targets) { lo[i] = std::min(lo[i], portX(nl, p)); hi[i] = std::max(hi[i], portX(nl, p)); }
                trivial[i] = gap[i].sources.size() == 1 && gap[i].targets.size() == 1 && hi[i] - lo[i] < kEps;
            }
            auto inside = [&](int f, double x) { return x > lo[f] + kEps && x < hi[f] - kEps; };
            for (int f = 0; f < n; ++f) {
                if (trivial[f]) continue;
                for (int e = 0; e < n; ++e) {
                    if (e == f) continue;
                    if (trivial[e]) {
                        if (inside(f, portX(nl, gap[e].sources[0]))) ++total;
                        continue;
                    }
                    if (f < e) for (int p : gap[e].sources) if (inside(f, portX(nl, p))) ++total;
                    if (f > e) for (int p : gap[e].targets) if (inside(f, portX(nl, p))) ++total;
                }
            }
        }
        return total;
    }

    // ── measure ───────────────────────────────────────────────────────────────
    LayoutTerms PortModel::measure(const std::unordered_map<Node*, NodeLayout>& nl) const {
        LayoutTerms t;
        double symmetry_cost = 0.0; // uneven spacing, each side with its own weight

        t.candidate_pairs = wishes_;
        {
            std::vector<char> met(wishes_, 0);
            for (const JogPair& j : jogs_)
                if (std::abs(portX(nl, j.a) - portX(nl, j.b)) < kEps) met[j.wish] = 1;
            for (char c : met) t.aligned_pairs += c;
        }

        for (const OverlapPair& o : overlaps_) {
            const double d = std::abs(portX(nl, o.a) - portX(nl, o.b));
            if (d < o.s - kEps) {
                ++t.overlaps;
                t.overlap_px += o.s - d;
            }
            t.clearance_px += std::clamp(o.S - d, 0.0, o.S - o.s);
        }

        for (const RealBox& box : boxes_) {
            const double x = nl.at(box.node).x;
            const double half = box.width / 2.0;
            for (const BoxSide* side : { &box.top, &box.bottom }) {
                const int k = static_cast<int>(side->ports.size());
                auto point = [&](int i) {
                    if (i == 0) return x - half;
                    if (i == k + 1) return x + half;
                    return portX(nl, side->ports[i - 1]);
                };
                for (int i = 1; i <= k; ++i) {
                    const double uneven = std::abs(point(i - 1) - 2.0 * point(i) + point(i + 1)) / box.width;
                    t.asymmetry += uneven;
                    symmetry_cost += side->symmetry * uneven; // weighed per side, as in build
                }
                const double least = box.width / (2.0 * (k + 1));
                for (int i = 0; i <= k && k > 0; ++i)
                    if (point(i + 1) - point(i) < least - kEps) { ++t.crowded_sides; break; }
            }
            // Each side apart (see build).
            for (const BoxSide* side : { &box.top, &box.bottom }) {
                if (side->ports.empty()) continue;
                const double mid = (portX(nl, side->ports.front()) + portX(nl, side->ports.back())) / 2.0;
                const double off = std::abs(x - mid) / box.width;
                t.off_centre += off;
                t.off_centre_far += std::max(0.0, off - kCentreNear);
            }
        }

        for (const Terminal& term : terminals_)
            t.terminal_offset += std::abs(portX(nl, term.port) - (portX(nl, term.first) + portX(nl, term.last)) / 2.0) / block_sep_;
        // Fans: a mirrored pair with one line aligned and the other not, and
        // how far their jogs are from mirror images.
        // A line aligned that the greedy did not align, while its mirror is
        // not aligned, breaks the fan; the mirror image of the jogs is only
        // asked of pairs the greedy aligned neither line of.
        for (const FanPair& f : fan_pairs_) {
            const double di = portX(nl, f.across_i) - portX(nl, f.own_i);
            const double dj = portX(nl, f.across_j) - portX(nl, f.own_j);
            const bool ai = std::abs(di) < kEps, aj = std::abs(dj) < kEps;
            if (!f.free && ((ai && !aj && !f.greedy_i) || (aj && !ai && !f.greedy_j))) ++t.fans_broken;
            const bool mirror_asked = f.free ? (!ai && !aj) : (!f.greedy_i && !f.greedy_j);
            if (mirror_asked) t.fan_asymmetry += std::abs(di + dj) / block_sep_;
        }
        for (const Terminal& fork : forks_)
            t.fork_offset += std::abs(portX(nl, fork.port) - (portX(nl, fork.first) + portX(nl, fork.last)) / 2.0) / block_sep_;

        // Every pair, wished or not: neither aligned nor tau apart.
        for (const auto* pairs : { &jogs_, &near_pairs_ })
            for (const JogPair& j : *pairs) {
                const double d = std::abs(portX(nl, j.a) - portX(nl, j.b));
                if (d < kEps || d >= near_ - kEps) continue;
                ++t.near_misses;
                t.near_miss += (near_ - d) / near_;
            }

        for (const auto& [layer, data] : layers_) {
            for (size_t i = 0; i < data.nodes.size(); ++i) {
                Node* b = data.nodes[i].get();
                t.bk_shift += std::abs(nl.at(b).x - bk_.at(b)) / block_sep_;
                if (i == 0) continue;
                Node* a = data.nodes[i - 1].get();
                if (nl.at(b).x - nl.at(a).x < layerSep(a, b) - kEps) ++t.box_overlaps;
                if (a->isDummy() && b->isDummy() && nl.at(b).x - nl.at(a).x < kComfortableSep - kEps) ++t.close_chains;
                t.gap_distortion += std::abs((nl.at(b).x - nl.at(a).x) - (bk_.at(b) - bk_.at(a))) / block_sep_;
            }
        }

        for (const Unit& u : units_) {
            if (!u.dummy) continue;
            double lo = std::numeric_limits<double>::max(), hi = std::numeric_limits<double>::lowest();
            for (Node* m : u.members) {
                const NodeLayout& l = nl.at(m);
                lo = std::min(lo, l.x); hi = std::max(hi, l.x);
                for (const Port& p : l.source_ports) { lo = std::min(lo, p.x); hi = std::max(hi, p.x); }
                for (const Port& p : l.target_ports) { lo = std::min(lo, p.x); hi = std::max(hi, p.x); }
            }
            if (hi - lo > kEps) ++t.chain_jogs;
        }

        t.crossings = countCrossings(nl);

        // A bent chain is a jog too (inside its middle dummy).
        t.objective = W_OVERLAP * t.overlap_px
            + W_CLEAR * t.clearance_px
            + W_JOG * (t.jogs() + t.chain_jogs)
            + W_CENTRE * t.off_centre
            + W_CENTRE_FAR * t.off_centre_far
            + symmetry_cost
            + W_TERMINAL * t.terminal_offset
            + W_NEAR * t.near_miss
            + W_FORK * t.fork_offset
            + W_FAN * t.fan_asymmetry
            + W_OVERLAP * t.fans_broken
            + W_GAP * t.gap_distortion
            + W_BK * t.bk_shift;
        return t;
    }

    // ── build ─────────────────────────────────────────────────────────────────
    mip::Model PortModel::build(int& binaries) {
        mip::Model m;
        binaries = 0;

        // lo <= e <= hi, the constant of e moved to the bounds and the columns
        // whose coefficients cancelled dropped.
        auto addRow = [&](const Lin& e, double lo, double hi) {
            Lin clean;
            for (size_t k = 0; k < e.idx.size(); ++k)
                if (e.val[k] != 0.0) clean.add(e.idx[k], e.val[k]);
            if (clean.idx.empty()) return;
            m.addRow(clean.idx, clean.val, lo == -mip::kInf ? lo : lo - e.c, hi == mip::kInf ? hi : hi - e.c);
        };
        // A column t >= |e| priced at cost. Every column's guess is the greedy
        // drawing, so t's is |e| there; the whole guess is checked at the end.
        auto addAbs = [&](const Lin& e, double cost) {
            const int t = m.addColumn(0.0, mip::kInf, cost, false, std::abs(e.eval(m.col_guess)));
            addRow(Lin(col(t)).add(e, -1.0), 0.0, mip::kInf);  // t - e >= 0
            addRow(Lin(col(t)).add(e, 1.0), 0.0, mip::kInf);   // t + e >= 0
            return t;
        };
        auto addBinary = [&](double cost, double guess) {
            ++binaries;
            return m.addColumn(0.0, 1.0, cost, true, guess);
        };

        // ── X of every unit, x of every real port ──────────────────────────────
        for (Unit& u : units_) u.col = m.addColumn(u.lo, u.hi, 0.0, false, u.start);
        for (PortVar& p : ports_) {
            if (p.node->isDummy()) p.col = units_[p.unit].col;
            else p.col = m.addColumn(p.lo, p.hi, 0.0, false, p.start);
        }
        auto X = [&](Node* n) { return col(units_[unit_of_.at(n)].col); };
        auto x = [&](int p) { return col(ports_[p].col); };

        // ── Layers: order, Brandes-Köpf's gaps and positions ───────────────────
        for (const auto& [layer, data] : layers_) {
            for (size_t i = 0; i < data.nodes.size(); ++i) {
                Node* b = data.nodes[i].get();
                addAbs(Lin(X(b)).constant(-bk_.at(b)), W_BK / block_sep_);
                if (i == 0) continue;
                Node* a = data.nodes[i - 1].get();
                const Unit& ua = units_[unit_of_.at(a)];
                const Unit& ub = units_[unit_of_.at(b)];
                const double sep = layerSep(a, b);
                Lin gap = X(b); gap.add(X(a), -1.0);
                if (ub.lo - ua.hi < sep) addRow(gap, sep, mip::kInf);
                addAbs(Lin(gap).constant(-(bk_.at(b) - bk_.at(a))), W_GAP / block_sep_);
            }
        }

        // ── Boxes: ports on the box, port order, symmetry, recentring ──────────
        for (const RealBox& box : boxes_) {
            const double half = box.width / 2.0;
            const Lin Xv = X(box.node);
            for (const BoxSide* side : { &box.top, &box.bottom }) {
                const int k = static_cast<int>(side->ports.size());
                for (int i = 0; i < k; ++i) {
                    Lin on_box = x(side->ports[i]); on_box.add(Xv, -1.0);
                    addRow(on_box, -half + side->margin, half - side->margin);
                    if (i + 1 < k) {
                        Lin step = x(side->ports[i + 1]); step.add(x(side->ports[i]), -1.0);
                        addRow(step, side->delta, mip::kInf);
                    }
                }
                auto point = [&](int i) {
                    if (i == 0) return Lin(Xv).constant(-half);
                    if (i == k + 1) return Lin(Xv).constant(half);
                    return x(side->ports[i - 1]);
                };
                for (int i = 1; i <= k; ++i) {
                    Lin d = point(i - 1); d.add(point(i), -2.0); d.add(point(i + 1), 1.0);
                    addAbs(d, side->symmetry / box.width);
                }
            }

            // Centred on each side apart: under the middle of its target ports and
            // over the middle of its source ports. (Measured on both sides together,
            // a box under its parent's line but well off its children's middle,
            // or the other way round, looked centred.)
            for (const BoxSide* side : { &box.top, &box.bottom }) {
                if (side->ports.empty()) continue;
                Lin centre = Xv;
                centre.add(x(side->ports.front()), -0.5);
                centre.add(x(side->ports.back()), -0.5);
                // t = |offset|, and what it exceeds kCentreNear of the width by.
                const int t = addAbs(centre, W_CENTRE / box.width);
                const double near_px = kCentreNear * box.width;
                const int far = m.addColumn(0.0, mip::kInf, W_CENTRE_FAR / box.width, false,
                    std::max(0.0, m.col_guess[t] - near_px));
                addRow(Lin(col(far)).add(t, -1.0), -near_px, mip::kInf); // far >= t - near
            }
        }

        // ── Lone roots and leaves under the middle of their hyperedge ──────────
        for (const Terminal& term : terminals_) {
            Lin d = x(term.port);
            d.add(x(term.first), -0.5);
            d.add(x(term.last), -0.5);
            addAbs(d, W_TERMINAL / block_sep_);
        }

        // ── Dummy stems under (or over) the middle of their fork ───────────────
        for (const Terminal& fork : forks_) {
            Lin d = x(fork.port);
            d.add(x(fork.first), -0.5);
            d.add(x(fork.last), -0.5);
            addAbs(d, W_FORK / block_sep_);
        }

        // ── Jogs ───────────────────────────────────────────────────────────────
        //
        // The objective's W_JOG * Σ (1 - z) is written as -W_JOG * z: the
        // constant does not change the optimum.
        std::unordered_map<int, std::vector<int>> z_of_port;
        std::map<std::pair<int, int>, int> z_of_pair; // (source port, target port) of a jog -> z
        // A pair is aligned (z = 1), or at least tau apart, or nu pays for
        // what is missing (W_NEAR at one px, nothing at tau). y picks the side
        // (0: b right of a, 1: a right of b).
        auto addNearMiss = [&](const JogPair& j, int z) {
            const PortVar& a = ports_[j.a];
            const PortVar& b = ports_[j.b];
            const double diff = b.start - a.start;
            const bool aligned = std::abs(diff) < kEps;
            const int y = addBinary(0.0, diff < -kEps ? 1.0 : 0.0);
            const int nu = m.addColumn(0.0, near_, W_NEAR / near_, false,
                aligned ? 0.0 : std::max(0.0, near_ - std::abs(diff)));
            const double Ma = near_ + a.hi - b.lo, Mb = near_ + b.hi - a.lo;
            addRow(Lin(x(j.b)).add(a.col, -1.0).add(nu, 1.0).add(z, near_).add(y, Ma), near_, mip::kInf);
            addRow(Lin(x(j.a)).add(b.col, -1.0).add(nu, 1.0).add(z, near_).add(y, -Mb), near_ - Mb, mip::kInf);
        };
        for (const JogPair& j : jogs_) {
            const PortVar& a = ports_[j.a];
            const PortVar& b = ports_[j.b];
            const bool aligned = std::abs(a.start - b.start) < kEps;
            const int z = addBinary(-W_JOG, aligned ? 1.0 : 0.0);
            if (j.keep) m.col_lower[z] = 1.0; // an only child the greedy lined up: stays so
            z_of_pair[{ j.a, j.b }] = z;
            const double M1 = a.hi - b.lo, M2 = b.hi - a.lo;
            addRow(Lin(x(j.a)).add(b.col, -1.0).add(z, M1), -mip::kInf, M1);
            addRow(Lin(x(j.b)).add(a.col, -1.0).add(z, M2), -mip::kInf, M2);
            z_of_port[j.a].push_back(z);
            z_of_port[j.b].push_back(z);
            // A wish not met must not be a near-miss either: a jog of a few
            // px reads as a failed alignment.
            addNearMiss(j, z);
        }

        // ── Near-misses ────────────────────────────────────────────────────────
        //
        // For a pair of a multi-port hyperedge: aligned (z = 1), or at least τ
        // apart, or ν pays for what is missing (W_NEAR at one px, nothing at τ).
        // y picks the side (0: b right of a, 1: a right of b).
        for (const JogPair& j : near_pairs_) {
            const PortVar& a = ports_[j.a];
            const PortVar& b = ports_[j.b];
            const double diff = b.start - a.start;
            const bool aligned = std::abs(diff) < kEps;
            const int z = addBinary(0.0, aligned ? 1.0 : 0.0);
            const double M1 = a.hi - b.lo, M2 = b.hi - a.lo;
            addRow(Lin(x(j.a)).add(b.col, -1.0).add(z, M1), -mip::kInf, M1);
            addRow(Lin(x(j.b)).add(a.col, -1.0).add(z, M2), -mip::kInf, M2);
            z_of_port[j.a].push_back(z);
            z_of_port[j.b].push_back(z);
            addNearMiss(j, z);
        }

        for (const auto& [port, zs] : z_of_port) {
            if (zs.size() < 2) continue;
            Lin sum;
            for (int z : zs) sum.add(z, 1.0);
            addRow(sum, -mip::kInf, 1.0);
        }

        // ── Fans: no new lopsided alignment, jogs mirror images ───────────────
        for (const FanPair& f : fan_pairs_) {
            auto zOf = [&](int own, int across) {
                auto it = z_of_pair.find(ports_[own].source ? std::make_pair(own, across) : std::make_pair(across, own));
                return it != z_of_pair.end() ? it->second : -1;
            };
            const int zi = zOf(f.own_i, f.across_i), zj = zOf(f.own_j, f.across_j);
            // A line may be aligned only if its mirror is too, or if the greedy
            // aligned it: z_i <= z_j + greedy_i and z_j <= z_i + greedy_j (a
            // line that cannot be aligned counts as z = 0). Nothing forces an
            // alignment, the greedy's included.
            auto onlyWith = [&](int z_line, int z_mirror, bool greedy) {
                if (z_line < 0 || greedy) return;
                if (z_mirror >= 0) addRow(Lin(col(z_line)).add(z_mirror, -1.0), -mip::kInf, 0.0);
                else addRow(Lin(col(z_line)), 0.0, 0.0);
            };
            Lin d = x(f.across_i);
            d.add(x(f.own_i), -1.0);
            d.add(x(f.across_j), 1.0);
            d.add(x(f.own_j), -1.0);

            if (f.free) {
                // Either line may be aligned alone. Only while neither is, the
                // jogs are asked to be mirror images: t >= |d| - M (z_i + z_j).
                const double M = (ports_[f.across_i].hi - ports_[f.own_i].lo) + (ports_[f.own_i].hi - ports_[f.across_i].lo)
                    + (ports_[f.across_j].hi - ports_[f.own_j].lo) + (ports_[f.own_j].hi - ports_[f.across_j].lo);
                const int t = m.addColumn(0.0, mip::kInf, W_FAN / block_sep_, false, 0.0);
                Lin plus = Lin(col(t)).add(d, -1.0), minus = Lin(col(t)).add(d, 1.0);
                for (int z : { zi, zj }) if (z >= 0) { plus.add(z, M); minus.add(z, M); }
                addRow(plus, 0.0, mip::kInf);
                addRow(minus, 0.0, mip::kInf);
                // Its start must satisfy both rows.
                double tz = 0.0;
                for (int z : { zi, zj }) if (z >= 0) tz += m.col_guess[z];
                m.col_guess[t] = std::max(0.0, std::abs(d.eval(m.col_guess)) - M * tz);
                continue;
            }

            onlyWith(zi, zj, f.greedy_i);
            onlyWith(zj, zi, f.greedy_j);
            if (f.greedy_i || f.greedy_j) continue; // no mirror image asked
            addAbs(d, W_FAN / block_sep_);
        }

        // ── Vertical overlaps ──────────────────────────────────────────────────
        //
        // Which edge's bar a port is an end of, in the greedy drawing: the side
        // of a pair with such a port decides a crossing, so it stays.
        std::vector<char> is_end(ports_.size(), 0);
        for (const auto& gap : gaps_)
            for (const EdgePorts& ep : gap) {
                double lo = std::numeric_limits<double>::max(), hi = std::numeric_limits<double>::lowest();
                for (const auto* list : { &ep.sources, &ep.targets })
                    for (int p : *list) { lo = std::min(lo, ports_[p].start); hi = std::max(hi, ports_[p].start); }
                for (const auto* list : { &ep.sources, &ep.targets })
                    for (int p : *list)
                        if (std::abs(ports_[p].start - lo) < kEps || std::abs(ports_[p].start - hi) < kEps) is_end[p] = 1;
            }

        for (const OverlapPair& o : overlaps_) {
            const PortVar& a = ports_[o.a];
            const PortVar& b = ports_[o.b];
            const double diff = b.start - a.start; // > 0: b right of a
            const double d = std::abs(diff);
            const bool decides_crossing = is_end[o.a] || is_end[o.b];

            // The shortfall from S: first κ (up to S - s, cheap), then σ.
            const int kappa = o.S - o.s > kEps
                ? m.addColumn(0.0, o.S - o.s, W_CLEAR, false, std::clamp(o.S - d, 0.0, o.S - o.s))
                : -1;
            auto withSlack = [&](Lin e, int sigma) {
                e.add(sigma, 1.0);
                if (kappa >= 0) e.add(kappa, 1.0);
                return e;
            };

            if (decides_crossing && d > kEps) {
                const bool b_right = diff > 0;
                const double worst = b_right ? o.S + a.hi - b.lo : o.S + b.hi - a.lo;
                const int sigma = m.addColumn(0.0, std::max(0.0, worst), W_OVERLAP, false, std::max(0.0, o.s - d));
                const Lin sep = b_right ? Lin(x(o.b)).add(a.col, -1.0) : Lin(x(o.a)).add(b.col, -1.0);
                addRow(withSlack(sep, sigma), o.S, mip::kInf);
            }
            else {
                // y = 0: b right of a, y = 1: a right of b.
                const double M1 = o.S + a.hi - b.lo, M2 = o.S + b.hi - a.lo;
                const int y = addBinary(0.0, diff < -kEps ? 1.0 : 0.0);
                const int sigma = m.addColumn(0.0, o.s, W_OVERLAP, false, std::max(0.0, o.s - d));
                addRow(withSlack(Lin(x(o.b)).add(a.col, -1.0), sigma).add(y, M1), o.S, mip::kInf);
                addRow(withSlack(Lin(x(o.a)).add(b.col, -1.0), sigma).add(y, -M2), o.S - M2, mip::kInf);
            }
        }

        // ── Is the greedy drawing a valid start? ───────────────────────────────
        //
        // Usually it is (the trust region and the margins were made to contain
        // it); not when, for instance, the greedy bent a dummy chain that cannot
        // be straightened where it is. The solver then starts from scratch.
        bool valid = true;
        for (size_t c = 0; c < m.col_guess.size() && valid; ++c)
            if (m.col_guess[c] < m.col_lower[c] - kFeasTol || m.col_guess[c] > m.col_upper[c] + kFeasTol) valid = false;
        for (size_t r = 0; r < m.rows.size() && valid; ++r) {
            double v = 0.0;
            for (size_t k = 0; k < m.rows[r].idx.size(); ++k) v += m.rows[r].val[k] * m.col_guess[m.rows[r].idx[k]];
            if (v < m.rows[r].lo - kFeasTol || v > m.rows[r].hi + kFeasTol) valid = false;
        }
        m.guess_valid = valid;
        return m;
    }

    // ── write ─────────────────────────────────────────────────────────────────
    //
    // Puts a solution into 'nl': every unit's X on its members (and on the
    // ports of its dummies), every real port's x. Pairs the solver aligned
    // up to its tolerance are made exactly equal, as the renderer only draws
    // a straight line for identical x's.
    void PortModel::write(const std::vector<double>& xv, std::unordered_map<Node*, NodeLayout>& nl) const {
        for (const Unit& u : units_)
            for (Node* m : u.members) {
                NodeLayout& l = nl.at(m);
                l.x = xv[u.col];
                if (u.dummy) {
                    for (Port& p : l.source_ports) p.x = l.x;
                    for (Port& p : l.target_ports) p.x = l.x;
                }
            }
        for (int p = 0; p < static_cast<int>(ports_.size()); ++p) {
            const PortVar& v = ports_[p];
            if (v.node->isDummy()) continue;
            NodeLayout& l = nl.at(v.node);
            (v.source ? l.source_ports : l.target_ports)[v.index].x = xv[v.col];
        }
        for (const JogPair& j : jogs_) {
            const PortVar& a = ports_[j.a];
            const PortVar& b = ports_[j.b];
            Port& pa = (a.source ? nl.at(a.node).source_ports : nl.at(a.node).target_ports)[a.index];
            Port& pb = (b.source ? nl.at(b.node).source_ports : nl.at(b.node).target_ports)[b.index];
            if (pa.x == pb.x || std::abs(pa.x - pb.x) >= 1e-5) continue;
            if (!b.node->isDummy()) pb.x = pa.x;
            else if (!a.node->isDummy()) pa.x = pb.x;
        }
    }

    // ── relaxFreeChains ───────────────────────────────────────────────────────
    //
    // After the solve, the "both ends None" pass of placeDummyChains
    // (solveBothEndsNone). The state of every chain end is computed again on
    // the MIP's drawing, as resolveChainEnd does it on the greedy's
    // (chainEndState), and a chain is only moved when both of its ends are
    // None: neither aligned nor wanting to align with its hyperedge's ports
    // across, nor in conflict with a vertical segment it shares heights with.
    // Chains are visited one by one on the drawing as it is being changed, so
    // a chain moved earlier counts for the states of the next ones.
    //
    // A chain with both ends None has nothing pinning it. It stays within the
    // separation of the boxes beside it in every layer and between the
    // nearest foreign ports on either side in every gap it runs through, so
    // it passes no box and no other line. Foreign means every port but those
    // across the gap of its two ends' hyperedges (the lines it joins at a
    // bar from the other side, which it cannot cross).
    //
    // Inside that space:
    //   - it keeps kFreeChainSep (3 * MIN_VERTICAL_SEP) from the foreign ports,
    //     when there is room for it; when there is not, it is centred between
    //     them as the greedy pass does;
    //   - within the room left, it goes where its two ends' bars are shortest
    //     (closest to the span of each end's hyperedge), so a chain left far
    //     from its own lines comes back to them;
    //   - and it is lined up with a port across if one is within that room: a
    //     chain end's jog removed (W_JOG), as in the model. It is never moved
    //     into a near-miss with a port across (priced as an overlap, W_OVERLAP).
    // Ties keep the chain closest to where it is. Returns how many chains moved.
    PortModel::EndState PortModel::chainEndState(const std::unordered_map<Node*, NodeLayout>& nl,
        int port, const std::vector<std::vector<int>>& overlaps_of_port) const
    {
        const PortVar& v = ports_[port];
        const double x = portX(nl, port);
        const bool top = !v.source; // the top end of a chain is its top member's target port

        // The stem of a fork wants the fork's middle (the greedy's Centre).
        if (stems_.count(port)) return EndState::Centre;

        // Alignment (resolveChainEnd's near candidates): the ports of the end's
        // hyperedge across the gap, within half their box's width of the chain.
        // The closest one decides. A dummy one (width 0) only counts when it is
        // exactly on the chain's line; otherwise the greedy pushes the end for
        // clarity, with no conflict check: None.
        if (v.order >= 0) {
            const EdgePorts& ep = gaps_[v.gap][v.order];
            int closest = -1;
            double closest_d = std::numeric_limits<double>::max();
            for (int q : top ? ep.sources : ep.targets) {
                if (ports_[q].unit == v.unit) continue;
                const double d = std::abs(portX(nl, q) - x);
                const double reach = ports_[q].node->isDummy() ? 0.0 : ports_[q].node->getWidth() / 2.0;
                if (d <= reach + kEps && d < closest_d) { closest = q; closest_d = d; }
            }
            if (closest >= 0) {
                if (!ports_[closest].node->isDummy()) return EndState::Aligned;
                return closest_d < kEps ? EndState::Aligned : EndState::None;
            }
        }

        // Conflict: a vertical segment sharing heights with the end's one
        // (one of its overlap pairs) closer than their separation.
        for (int o : overlaps_of_port[port]) {
            const OverlapPair& pair = overlaps_[o];
            if (std::abs(portX(nl, pair.a) - portX(nl, pair.b)) < pair.s - kEps) return EndState::Conflict;
        }
        return EndState::None;
    }

    int PortModel::relaxFreeChains(std::unordered_map<Node*, NodeLayout>& nl) const {
        std::unordered_map<int, int> gap_of_layer;
        for (int g = 0; g < static_cast<int>(gap_layer_.size()); ++g) gap_of_layer[gap_layer_[g]] = g;
        std::unordered_map<Node*, std::pair<int, int>> place; // node -> (layer, index in it)
        for (const auto& [layer, data] : layers_)
            for (int i = 0; i < static_cast<int>(data.nodes.size()); ++i) place[data.nodes[i].get()] = { layer, i };

        // Every dummy's two ports, and every port's overlap pairs.
        std::unordered_map<Node*, int> target_port_of, source_port_of;
        for (int p = 0; p < static_cast<int>(ports_.size()); ++p)
            if (ports_[p].node->isDummy()) (ports_[p].source ? source_port_of : target_port_of)[ports_[p].node] = p;
        std::vector<std::vector<int>> overlaps_of_port(ports_.size());
        for (int o = 0; o < static_cast<int>(overlaps_.size()); ++o) {
            overlaps_of_port[overlaps_[o].a].push_back(o);
            overlaps_of_port[overlaps_[o].b].push_back(o);
        }

        int moved = 0;
        for (int ui = 0; ui < static_cast<int>(units_.size()); ++ui) {
            const Unit& u = units_[ui];
            if (!u.dummy) continue;

            // Both ends None, on the drawing as it is now.
            auto top_port = target_port_of.find(u.members.front());
            auto bottom_port = source_port_of.find(u.members.back());
            if (top_port == target_port_of.end() || bottom_port == source_port_of.end()) continue;
            if (chainEndState(nl, top_port->second, overlaps_of_port) != EndState::None) continue;
            if (chainEndState(nl, bottom_port->second, overlaps_of_port) != EndState::None) continue;

            const double x = nl.at(u.members.front()).x;
            const int top = u.members.front()->getLayer(), bottom = u.members.back()->getLayer();
            // Only a straight chain (the greedy may have bent one): moving a
            // bent one to a single x would sweep its other part past lines.
            bool straight = true;
            for (Node* m : u.members) {
                const NodeLayout& l = nl.at(m);
                if (std::abs(l.x - x) > kEps) straight = false;
                for (const Port& p : l.source_ports) if (std::abs(p.x - x) > kEps) straight = false;
                for (const Port& p : l.target_ports) if (std::abs(p.x - x) > kEps) straight = false;
            }
            if (!straight) continue;

            // The gaps the chain runs through: above its top member down to
            // below its bottom one.
            std::vector<int> gaps;
            for (int layer = top - 1; layer <= bottom; ++layer) {
                auto it = gap_of_layer.find(layer);
                if (it != gap_of_layer.end()) gaps.push_back(it->second);
            }

            // The hyperedges of the chain's two ends, and their ports across
            // (above the top end's bar, below the bottom end's one).
            struct End { const EdgePorts* ep; const std::vector<int>* across; int port; };
            std::vector<End> ends;
            std::unordered_set<int> across_ports;
            for (const int p : { top_port->second, bottom_port->second }) {
                const PortVar& v = ports_[p];
                if (v.order < 0) continue;
                const EdgePorts& ep = gaps_[v.gap][v.order];
                const auto* across = v.source ? &ep.targets : &ep.sources;
                ends.push_back({ &ep, across, p });
                across_ports.insert(across->begin(), across->end());
            }

            constexpr double kLowest = std::numeric_limits<double>::lowest();
            constexpr double kHighest = std::numeric_limits<double>::max();
            bool free = true;
            double lo_p = kLowest, hi_p = kHighest; // nearest foreign ports
            for (int g : gaps) {
                for (const EdgePorts& ep : gaps_[g])
                    for (const auto* list : { &ep.sources, &ep.targets })
                        for (int p : *list) {
                            if (ports_[p].unit == ui || across_ports.count(p)) continue;
                            const double px = portX(nl, p);
                            // A port on the chain's line: there is no side to keep
                            // it on, so the chain stays.
                            if (std::abs(px - x) < kEps) free = false;
                            else if (px < x) lo_p = std::max(lo_p, px);
                            else hi_p = std::min(hi_p, px);
                        }
            }
            if (!free) continue;

            double lo_b = kLowest, hi_b = kHighest; // the boxes beside it, at block_sep_
            for (Node* m : u.members) {
                const auto [layer, i] = place.at(m);
                const auto& nodes = layers_.at(layer).nodes;
                if (i > 0) {
                    Node* l = nodes[i - 1].get();
                    lo_b = std::max(lo_b, nl.at(l).x + layerSep(l, m));
                }
                if (i + 1 < static_cast<int>(nodes.size())) {
                    Node* r = nodes[i + 1].get();
                    hi_b = std::min(hi_b, nl.at(r).x - layerSep(m, r));
                }
            }
            if (!(std::max(lo_p, lo_b) < std::min(hi_p, hi_b))) continue;

            // The room keeping kFreeChainSep from the foreign ports.
            const double room_lo = std::max(lo_p == kLowest ? kLowest : lo_p + kFreeChainSep, lo_b);
            const double room_hi = std::min(hi_p == kHighest ? kHighest : hi_p - kFreeChainSep, hi_b);

            double target = x;
            if (room_lo > room_hi) {
                // No such room: centred between the foreign ports (or as far
                // from the only one as the boxes allow), as the greedy does.
                if (lo_p == kLowest && hi_p == kHighest) continue;
                const double mid = lo_p == kLowest ? hi_p - kFreeChainSep
                    : hi_p == kHighest ? lo_p + kFreeChainSep
                    : (lo_p + hi_p) / 2.0;
                target = std::clamp(mid, lo_b, hi_b);
                if (!(lo_p < target && target < hi_p)) continue;
            } else {
                auto into = [&](double t) { return std::clamp(t, room_lo, room_hi); };
                // Where a chain may still stand: MIN_VERTICAL_SEP from the
                // foreign ports. Only an alignment with a port across goes
                // there (outside the room above); the clearance it gives up
                // below 2 * MIN_VERTICAL_SEP is priced as in the model (W_CLEAR).
                const double hard_lo = std::max(lo_p == kLowest ? kLowest : lo_p + MIN_VERTICAL_SEP, lo_b);
                const double hard_hi = std::min(hi_p == kHighest ? kHighest : hi_p - MIN_VERTICAL_SEP, hi_b);
                auto clearance = [&](double t) {
                    double c = 0.0;
                    if (lo_p != kLowest) c += std::max(0.0, kComfortableSep - (t - lo_p));
                    if (hi_p != kHighest) c += std::max(0.0, kComfortableSep - (hi_p - t));
                    return W_CLEAR * c;
                };
                auto score = [&](double t) {
                    double cost = clearance(t);
                    for (const End& e : ends) {
                        // How far the chain stretches its end's bar, in block
                        // separations.
                        double a = kHighest, b = kLowest;
                        for (const auto* list : { &e.ep->sources, &e.ep->targets })
                            for (int p : *list) {
                                if (ports_[p].unit == ui) continue;
                                const double px = portX(nl, p);
                                a = std::min(a, px);
                                b = std::max(b, px);
                            }
                        if (a <= b) cost += (std::max(0.0, a - t) + std::max(0.0, t - b)) / block_sep_;
                        // Lined up with a port across, or a near-miss.
                        for (int q : *e.across) {
                            const double d = std::abs(portX(nl, q) - t);
                            if (d < kEps) cost -= W_JOG; // a chain end lined up: a wish met
                            // Not a choice this pass makes: a chain is never
                            // moved into a near-miss (priced as an overlap).
                            else if (d < near_) cost += W_OVERLAP * (near_ - d) / near_;
                        }
                        // The chain end may be a line of a fan: never aligned
                        // unless its mirror is, and its jog a mirror image of
                        // its mirror's.
                        for (const bool as_i : { true, false }) {
                            const auto& index = as_i ? fan_of_across_ : fan_mirror_of_across_;
                            auto it = index.find(e.port);
                            if (it == index.end()) continue;
                            const FanPair& f = fan_pairs_[it->second];
                            const int own = as_i ? f.own_i : f.own_j;
                            const int m_own = as_i ? f.own_j : f.own_i, m_across = as_i ? f.across_j : f.across_i;
                            const bool greedy_own = as_i ? f.greedy_i : f.greedy_j;
                            const bool greedy_mirror = as_i ? f.greedy_j : f.greedy_i;
                            const double d_own = t - portX(nl, own);
                            const double d_mirror = portX(nl, m_across) - portX(nl, m_own);
                            const bool a_own = std::abs(d_own) < kEps, a_mirror = std::abs(d_mirror) < kEps;
                            if (!f.free && ((a_own && !a_mirror && !greedy_own) || (a_mirror && !a_own && !greedy_mirror)))
                                cost += 10.0 * W_OVERLAP;
                            const bool mirror_asked = f.free ? (!a_own && !a_mirror) : (!greedy_own && !greedy_mirror);
                            if (mirror_asked) cost += W_FAN * std::abs(d_own + d_mirror) / block_sep_;
                        }
                    }
                    return cost;
                };

                std::vector<double> candidates{ into(x) };
                for (const End& e : ends) {
                    for (const auto* list : { &e.ep->sources, &e.ep->targets })
                        for (int p : *list)
                            if (ports_[p].unit != ui) candidates.push_back(into(portX(nl, p)));
                    for (int q : *e.across) {
                        const double qx = portX(nl, q);
                        candidates.push_back(into(qx - near_));
                        candidates.push_back(into(qx + near_));
                        if (qx >= hard_lo && qx <= hard_hi) candidates.push_back(qx); // lined up, closer than the room
                    }
                }
                double best = kHighest;
                for (double t : candidates) {
                    const double c = score(t);
                    if (c < best - 1e-9 || (c < best + 1e-9 && std::abs(t - x) < std::abs(target - x))) {
                        best = c;
                        target = t;
                    }
                }
            }
            if (std::abs(target - x) < kEps) continue;
            for (Node* m : u.members) {
                NodeLayout& l = nl.at(m);
                l.x = target;
                for (Port& p : l.source_ports) p.x = target;
                for (Port& p : l.target_ports) p.x = target;
            }
            ++moved;
        }
        return moved;
    }

} // namespace port_assignment_mip_internal


// ============================================================================
// GraphicalHypergraph::refinePortsWithMIP
//
// Builds the model on the greedy drawing in node_layout_, solves it (Gurobi
// when it is usable, otherwise HiGHS; within the layout's
// SolveBudget::port_assignment_seconds) and keeps the MIP's
// drawing only when it scores better. Fills the
// thread's port_assignment_mip::lastReport().
// ============================================================================
namespace hypergraph_logic {
    using namespace port_assignment_mip_internal;

    void GraphicalHypergraph::refinePortsWithMIP(const std::unordered_map<Node*, double>& bk_x) {
        Report& report = port_assignment_mip::currentReport();
        report = Report{};

        // A non-finite x would make every bound and big-M of the model meaningless.
        bool all_finite = true;
        for (const auto& [layer, data] : layers_)
            for (const auto& n : data.nodes) {
                const NodeLayout& l = node_layout_.at(n.get());
                bool finite = std::isfinite(l.x) && std::isfinite(bk_x.count(n.get()) ? bk_x.at(n.get()) : 0.0);
                for (const Port& p : l.source_ports) finite = finite && std::isfinite(p.x);
                for (const Port& p : l.target_ports) finite = finite && std::isfinite(p.x);
                all_finite = all_finite && finite;
            }

        // The last step of the greedy itself, whether or not the model runs:
        // its free dummy chains (both ends None) are brought next to their own
        // lines and lined up with a port when one is in reach (relaxFreeChains,
        // the same pass the model's drawing gets). Kept only when it adds no
        // crossing, no overlap and no box too close.
        if (all_finite) {
            PortModel greedy_model(layers_, node_layout_, bk_x, layout_settings_.block_sep);
            if (!greedy_model.empty()) {
                std::unordered_map<Node*, NodeLayout> relaxed = node_layout_;
                const int moved = greedy_model.relaxFreeChains(relaxed);
                if (moved > 0) {
                    const LayoutTerms before = greedy_model.measure(node_layout_);
                    const LayoutTerms after = greedy_model.measure(relaxed);
                    if (after.crossings <= before.crossings && after.overlaps <= before.overlaps
                        && after.box_overlaps <= before.box_overlaps) {
                        node_layout_ = std::move(relaxed);
                        report.greedy_relaxed_chains = moved;
                    }
                }
            }
        }

        if (!port_assignment_mip::isEnabled()) return;
        if (port_assignment_mip::keepGreedyLayout()) report.greedy_layout = node_layout_;
        if (!all_finite) { report.outcome = "greedy drawing has a non-finite x"; return; }

        PortModel model(layers_, node_layout_, bk_x, layout_settings_.block_sep);
        if (model.empty()) { report.outcome = "no ports"; return; }
        report.greedy = model.measure(node_layout_);

        mip::Model mip_model = model.build(report.binaries);
        report.columns = static_cast<int>(mip_model.col_lower.size());
        report.rows = static_cast<int>(mip_model.rows.size());
        report.warm_start = mip_model.guess_valid;
        report.ran = true;

        // The very last step of the drawing gets the layout's budget for it
        // (SolveBudget::port_assignment_seconds: 1 s for a full layout, 0.65 s
        // after an edit), whatever backend runs it: HiGHS, when Gurobi fails,
        // only gets what Gurobi left.
        const double time_limit = solve_budget_.port_assignment_seconds;
        const auto t0 = std::chrono::steady_clock::now();
        auto elapsed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
        mip::SolveResult result;
        if (gurobiInUse()) {
            report.backend = "Gurobi";
            result = mip::solveWithGurobi(mip_model, time_limit);
        }
        // HiGHS steps in when Gurobi is not there or failed to run, with what is
        // left of the budget; not when Gurobi ran out of time.
        if (!result.success && !result.out_of_time && elapsed() < time_limit) {
            report.backend = "HiGHS";
            result = mip::solveWithHighs(mip_model, time_limit - elapsed());
        }
        report.solve_seconds = elapsed();
        report.optimal = result.optimal;
        report.mip_gap = result.mip_gap;

        if (!result.success) {
            // Infeasible: no straight chain and no box can stand within reach
            // of Brandes-Köpf without breaking a layer's order or separation.
            report.outcome = result.infeasible ? "infeasible" : "no solution in time";
            return;
        }

        std::unordered_map<Node*, NodeLayout> solved = node_layout_;
        model.write(result.col_value, solved);
        report.mip_solved = model.measure(solved);
        // The free chains are then moved towards their own lines (relaxFreeChains).
        // The drawing kept must itself score better than the greedy one, or the
        // greedy one stays: the moved drawing when it does, else the model's own.
        // The score alone decides: on every benchmark (CSV, Harris, North DAGs)
        // no drawing that scored better had more crossings.
        std::unordered_map<Node*, NodeLayout> relaxed = solved;
        report.relaxed_chains = model.relaxFreeChains(relaxed);
        const LayoutTerms relaxed_terms = model.measure(relaxed);
        const double greedy_objective = report.greedy.objective - 1e-9;
        const bool keep_relaxed = relaxed_terms.objective < greedy_objective;
        if (!keep_relaxed) report.relaxed_chains = 0;
        report.mip = keep_relaxed ? relaxed_terms : report.mip_solved;

        if (report.mip.objective >= greedy_objective) {
            report.outcome = "rejected: not better";
            return;
        }
        node_layout_ = std::move(keep_relaxed ? relaxed : solved);
        report.accepted = true;
        report.outcome = result.optimal ? "accepted (optimal)" : "accepted";
    }
} // namespace hypergraph_logic
