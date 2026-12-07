// ============================================================================
// chains.cpp
//
// Dummy chains: finding them, where each may stand and what it must keep away
// from (geometry); what each chain end wants (step 1 of placeDummyChains); and
// one position per chain from its two ends (step 2, and the pass itself).
// ============================================================================

#include "PortAssignmentInternal.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <queue>
#include <unordered_map>
#include <unordered_set>

// ============================================================================
// Dummy chains: finding them (findDummyChains), where each may stand
// (chainSeparationWindow) and the regions it must keep away from at each end
// (forbiddenRegions).
// ============================================================================

namespace port_assignment_internal {

    using namespace hypergraph_logic;

    // ============================================================================
    // Dummy chain straightening
    // ============================================================================

    // ── DummyChain ────────────────────────────────────────────────────────────



    bool isChainLink(Node* a, Node* b) {
        if (!a->isDummy() || !b->isDummy()) return false;
        auto a_children = a->getChildren();
        if (a_children.size() != 1 || a_children[0].get() != b) return false;
        auto b_parents = b->getParents();
        if (b_parents.size() != 1 || b_parents[0].get() != a) return false;
        return true;
    }

    // A dummy with more than one child (a branch point) or more than one
    // parent (a merge point) can never be a chain-link's continuation, so it
    // always ends up as, respectively, the bottom or the top of its own chain.
    std::vector<DummyChain> findDummyChains(const std::map<int, LayerData>& layers) {
        std::vector<DummyChain> chains;
        std::unordered_set<Node*> visited;

        for (const auto& [layer, data] : layers) {
            for (const auto& node_ptr : data.nodes) {
                Node* d = node_ptr.get();
                if (!d->isDummy() || visited.count(d)) continue;

                // We found the start of a new chain
                DummyChain chain;
                Node* current = d;
                while (true) {
                    chain.members.push_back(current);
                    visited.insert(current);
                    auto children = current->getChildren();
                    if (children.size() != 1 || !isChainLink(current, children[0].get())) break;
                    current = children[0].get();
                }
                chain.top_layer = chain.members.front()->getLayer();
                chain.bottom_layer = chain.members.back()->getLayer();
                chains.push_back(std::move(chain));
            }
        }
        return chains;
    }

    // ── Per-chain geometry ────────────────────────────────────────────────────

    // The assigner that treats 'layer' as its upper_ side, if any, else the
    // one that treats it as its lower_ side.
    std::pair<PortAssigner*, bool> assignerForLayer(int layer,
        const std::vector<PortAssigner*>& assigners)
    {
        if (layer < static_cast<int>(assigners.size()) && assigners[layer])
            return { assigners[layer], true };
        if (layer > 0 && assigners[layer - 1])
            return { assigners[layer - 1], false };
        return { nullptr, false };
    }

    Interval memberLayerWindow(const LayerData& data, int idx,
        std::unordered_map<Node*, NodeLayout>& node_layout, double block_sep)
    {
        const auto& nodes = data.nodes;
        double low = std::numeric_limits<double>::lowest();
        double high = std::numeric_limits<double>::max();
        // The member's own half width counts too: a dummy is DUMMY_NODE_WIDTH
        // wide, and two neighbours keep neighbourSep between their centres
        // ((w_l + w_m) / 2 + block_sep, or less between two dummies).
        const double half_own = idx >= 0 ? nodes[idx]->getWidth() * 0.5 : 0.0;
        auto sep = [&](Node* other) {
            if (idx < 0) return other->getWidth() * 0.5 + half_own + block_sep;
            return neighbourSep(other, nodes[idx].get(), block_sep);
        };
        if (idx > 0) {
            Node* l = nodes[idx - 1].get();
            low = node_layout.at(l).x + sep(l);
        }
        if (idx < static_cast<int>(nodes.size()) - 1) {
            Node* r = nodes[idx + 1].get();
            high = node_layout.at(r).x - sep(r);
        }
        return { low, high };
    }

    // Intersection across every layer the chain crosses.
    Interval chainSeparationWindow(const DummyChain& chain,
        const std::map<int, LayerData>& layers,
        std::unordered_map<Node*, NodeLayout>& node_layout,
        const std::vector<PortAssigner*>& assigners, double block_sep)
    {
        double low = std::numeric_limits<double>::lowest();
        double high = std::numeric_limits<double>::max();
        for (Node* member : chain.members) {
            int layer = member->getLayer();
            auto [assigner, is_upper] = assignerForLayer(layer, assigners);
            int idx = assigner ? assigner->positionInLayer(member, is_upper) : -1;
            Interval w = memberLayerWindow(layers.at(layer), idx, node_layout, block_sep);
            low = std::max(low, w.first);
            high = std::min(high, w.second);
        }
        return { low, high };
    }

    // ── Forbidden regions for a dummy-chain boundary port ─────────────────────────
    std::vector<std::pair<double, double>> PortAssigner::forbiddenRegionsAsUpper(
        Node* upper_node, double min_sep, Node* skip) const
    {
        // Since the node is a dummy, just one source port can be found.
        Port& upper_port = node_layout_.at(upper_node).source_ports.front();
        std::vector<std::pair<double, double>> regions;
        for (const auto& node : lower_.nodes) {
            if (node.get() == skip) continue;

            for (const Port& p : node_layout_.at(node.get()).target_ports) {
                if (hyperedge_order_.at(upper_port.edge) > hyperedge_order_.at(p.edge)) {
                    regions.push_back({ p.x - min_sep, p.x + min_sep });
                }
            }
        }
        return regions;
    }

    std::vector<std::pair<double, double>> PortAssigner::forbiddenRegionsAsLower(
        Node* lower_node, double min_sep, Node* skip) const
    {
        // Since the node is a dummy, just one target port can be found.
        Port& lower_port = node_layout_.at(lower_node).target_ports.front();
        std::vector<std::pair<double, double>> regions;
        for (const auto& node : upper_.nodes) {
            if (node.get() == skip) continue;
            for (const Port& p : node_layout_.at(node.get()).source_ports) {
                if (hyperedge_order_.at(p.edge) > hyperedge_order_.at(lower_port.edge)) {
                    regions.push_back({ p.x - min_sep, p.x + min_sep });
                }
            }
        }
        return regions;
    }

    std::vector<Interval> topForbiddenRegions(const DummyChain& chain,
        double min_sep, const std::vector<PortAssigner*>& assigners)
    {
        int origin = chain.top_layer - 1;
        if (origin < 0 || origin >= static_cast<int>(assigners.size()) || !assigners[origin]) return {};
        return assigners[origin]->forbiddenRegionsAsLower(chain.members.front(), min_sep); // our port plays the lower role here
    }

    std::vector<Interval> bottomForbiddenRegions(const DummyChain& chain,
        double min_sep, const std::vector<PortAssigner*>& assigners)
    {
        int origin = chain.bottom_layer;
        if (origin >= static_cast<int>(assigners.size()) || !assigners[origin]) return {};
        return assigners[origin]->forbiddenRegionsAsUpper(chain.members.back(), min_sep); // our port plays the upper role here
    }

    std::vector<Interval> forbiddenRegions(const DummyChain& chain,
        std::vector<double> min_spacing, const std::vector<PortAssigner*>& assigners) {
        std::vector<Interval> result;

        result = topForbiddenRegions(chain, min_spacing[chain.top_layer - 1], assigners);
        for (const Interval& i : bottomForbiddenRegions(chain, min_spacing[chain.bottom_layer], assigners)) {
            result.push_back(i);
        }

        return normalize(result, false);
    }

} // namespace port_assignment_internal

// ============================================================================
// placeDummyChains, step 1: what each end of each chain wants (resolveChainEnd):
// a conflict to solve, an alignment (near or through a far corridor), the
// middle of a fork (resolveForkStem), or nothing in particular.
// ============================================================================

namespace port_assignment_internal {

    using namespace hypergraph_logic;

    std::vector<Interval> forbiddenFor(ChainPlacementContext& ctx, int i, bool is_top) {
        return is_top
            ? topForbiddenRegions(ctx.chains[i], ctx.min_spacing[ctx.chains[i].top_layer - 1], ctx.assigners) // A dummy chain cannot start at level 0
            : bottomForbiddenRegions(ctx.chains[i], ctx.min_spacing[ctx.chains[i].bottom_layer], ctx.assigners);
    }

    // A ForbiddenMovement end is already a forced, final position -- it never
    // yields further, so it jogs against anything rather than being overridden
    // (see unifyChain).
    bool isForbiddenMovement(Kind k) {
        return k == Kind::ConflictForbiddenMovement || k == Kind::AlignForbiddenMovement;
    }

    // Used when an end has neither an alignment nor a conflict need. Scans the
    // neighbouring layer's own ports for the nearest port to our left and to our
    // right, then either centres in that gap (if it's already tight) or offers
    // the sub-range that keeps a comfortable 1.5*MIN_VERTICAL_SEP clearance from
    // each neighbour (if the gap can spare it). Seeding the bounds from
    // sep_window[idx] (rather than +/-infinity) means the port scan can only
    // tighten them further, never loosen them past the box-separation window
    // every other Kind is already built from.
    void pushForClarity(ChainPlacementContext& ctx, int idx, bool i_is_top) {
        int scan_layer = i_is_top ? ctx.chains[idx].top_layer - 1 : ctx.chains[idx].bottom_layer + 1;
        NodeLayout& nl = ctx.node_layout.at(i_is_top ? ctx.chains[idx].members.front() : ctx.chains[idx].members.back());
        double chain_x = nl.x;
        Hyperedge* edge = i_is_top ? nl.target_ports.front().edge : nl.source_ports.front().edge;

        double left_bound = ctx.sep_window[idx].first;
        double right_bound = ctx.sep_window[idx].second;
        for (const auto& n : ctx.layers.at(scan_layer).nodes) {
            auto& ports = i_is_top ? ctx.node_layout.at(n.get()).source_ports : ctx.node_layout.at(n.get()).target_ports;
            for (const Port& p : ports) {
                if (i_is_top ? !ctx.assigners[edge->getLayer()]->edgeOrderedBefore(edge, p.edge) :
                               !ctx.assigners[edge->getLayer()]->edgeOrderedBefore(p.edge, edge)) continue;
                if (p.x < chain_x) left_bound = std::max(left_bound, p.x);
                else if (p.x > chain_x) right_bound = std::min(right_bound, p.x);
            }
        }

        if (right_bound - left_bound < 4.0 * MIN_VERTICAL_SEP) {
            double mid = (left_bound + right_bound) * 0.5;
            desiredSlot(ctx, idx, i_is_top) = { { mid, mid } };
            tieBreakSlot(ctx, idx, i_is_top) = mid;
        }
        else {
            Interval shrunk = { left_bound + 2.0 * MIN_VERTICAL_SEP, right_bound - 2.0 * MIN_VERTICAL_SEP };
            desiredSlot(ctx, idx, i_is_top) = { shrunk };
            tieBreakSlot(ctx, idx, i_is_top) = nearestInAny({ shrunk }, chain_x, chain_x);
        }
    }

    // Tier 5 for the "both ends None" case: a single combined scan across both
    // neighbouring layers at once (rather than the two independent pushForClarity
    // results), since both ends are purely cosmetic here and a single shared x
    // is always preferable to jogging between two arbitrary cosmetic picks.
    double solveBothEndsNone(ChainPlacementContext& ctx, int idx) {
        int scan_layers[2] = { ctx.chains[idx].top_layer - 1, ctx.chains[idx].bottom_layer + 1 };
        double chain_x = ctx.node_layout.at(ctx.chains[idx].members.front()).x;

        double left_bound = ctx.sep_window[idx].first;
        double right_bound = ctx.sep_window[idx].second;
        for (int side = 0; side < 2; ++side) {
            bool is_top_side = (side == 0);
            for (const auto& n : ctx.layers.at(scan_layers[side]).nodes) {
                Hyperedge* edge = is_top_side ? ctx.node_layout.at(ctx.chains[idx].members.front()).target_ports.front().edge :
                    ctx.node_layout.at(ctx.chains[idx].members.back()).source_ports.front().edge;
                auto& ports = is_top_side ? ctx.node_layout.at(n.get()).source_ports : ctx.node_layout.at(n.get()).target_ports;
                for (const Port& p : ports) {
                    if(is_top_side ? !ctx.assigners[edge->getLayer()]->edgeOrderedBefore(edge, p.edge) :
                        !ctx.assigners[edge->getLayer()]->edgeOrderedBefore(p.edge, edge)) continue;
                    if (p.x < chain_x) left_bound = std::max(left_bound, p.x);
                    else if (p.x > chain_x) right_bound = std::min(right_bound, p.x);
                }
            }
        }

        if (right_bound - left_bound < 4.0 * MIN_VERTICAL_SEP)
            return (left_bound + right_bound) * 0.5;
        return nearestInAny({ { left_bound + 2.0 * MIN_VERTICAL_SEP, right_bound - 2.0 * MIN_VERTICAL_SEP } }, chain_x, chain_x);
    }

    // Settles one side of a chain-vs-chain conflict (see resolveChainEnd):
    // chain_idx tries to move into 'interval', clamped against its own
    // separation window and combined (top+bottom) forbidden regions.
    // 'interval' is a half line (-inf, m - s] or [m + s, +inf): the chain aims
    // at its finite end, the one next to the middle point of both chains.
    void resolveHalfOfDummyConflict(ChainPlacementContext& ctx, int chain_idx, Interval interval, bool is_top) {
        const double aim = std::isinf(interval.second) ? interval.first : interval.second;
        auto allowed_space = subtractRegions(ctx.sep_window[chain_idx], ctx.forbidden_regions[chain_idx]);
        auto intersection = intersectWithInterval(allowed_space, interval);
        if (intersection.empty()) {
            desiredSlot(ctx, chain_idx, is_top) = { { aim, aim } };
            settledSlot(ctx, chain_idx, is_top) = Kind::ConflictForbiddenMovement;
        }
        else {
            desiredSlot(ctx, chain_idx, is_top) = intersection;
            tieBreakSlot(ctx, chain_idx, is_top) = nearestInAny(intersection, aim, aim);
            settledSlot(ctx, chain_idx, is_top) = Kind::ConflictFull;
        }
    }


    // Checks whether the vertical corridor [lo, hi] is genuinely clear across
    // every layer from top_layer to bottom_layer (inclusive): no real node's
    // box and no real node's port (other than the two specific ports being
    // aligned) falls inside it. 
    bool corridorIsClear(ChainPlacementContext& ctx, double lo, double hi,
        int top_layer, int bottom_layer)
    {
        for (int layer = top_layer; layer <= bottom_layer; ++layer) {
            auto it = ctx.layers.find(layer);
            if (it == ctx.layers.end()) continue;
            for (const auto& node_ptr : it->second.nodes) {
                Node* n = node_ptr.get();
                const NodeLayout& nl = ctx.node_layout.at(n);

                if (!n->isDummy()) {
                    const double half_w = n->getWidth() * 0.5;
                    if (nl.x + half_w > lo && nl.x + half_w < hi) return false;
                    if (nl.x - half_w > lo && nl.x - half_w < hi) return false;
                }
                for (const Port& p : nl.source_ports) {
                    if (p.x > lo && p.x < hi) return false;
                }
                for (const Port& p : nl.target_ports) {
                    if (p.x > lo && p.x < hi) return false;
                }
            }
        }
        return true;
    }

    // ── Alignment candidates for one end of one chain ────────────────────────
    //
    // near: counterpart ports within half the counterpart's width of the chain, sorted by
    //       distance to it. These are aligned to directly (see resolveChainEnd).
    // far : corridors [lo, hi] between a counterpart port that is too far to
    //       align to directly and the closest coordinate where the ORIGINAL
    //       (pre-split) hyperedge lands on the opposite side of the chain,
    //       kept only when nothing lies inside the corridor. The chain is
    //       meant to sit in the middle of such a corridor (see
    //       resolveFarAlignment).
    struct FarPair {
        double lo, hi;
        Node* top_node;    Port* top_port;     // source port of the real node above the chain
        Node* bottom_node; Port* bottom_port;  // target port of the real node below the chain
        double mid() const { return (lo + hi) * 0.5; }
    };

    struct AlignCoord { double x; Node* node; Port* port; };

    struct EndAlignmentInfo {
        std::vector<std::pair<Node*, Port*>> near;
        std::vector<FarPair> far;
    };

    // Whether the span of the ports above the chain's top end (across the gap
    // above it) and that of the ports below its bottom end meet. True when an
    // end has no port across (nothing to compare).
    bool chainSpansMeet(ChainPlacementContext& ctx, int idx) {
        auto span = [&](bool top, double& lo, double& hi) {
            const NodeLayout& dl = ctx.node_layout.at(top ? ctx.chains[idx].members.front() : ctx.chains[idx].members.back());
            const auto& own = top ? dl.target_ports : dl.source_ports;
            lo = std::numeric_limits<double>::max();
            hi = std::numeric_limits<double>::lowest();
            if (own.empty()) return false;
            Hyperedge* edge = own.front().edge;
            for (const auto& n : top ? edge->getSources() : edge->getTargets()) {
                const NodeLayout& nl = ctx.node_layout.at(n.get());
                for (const Port& p : top ? nl.source_ports : nl.target_ports)
                    if (p.edge == edge) { lo = std::min(lo, p.x); hi = std::max(hi, p.x); }
            }
            return lo <= hi;
        };
        double tlo, thi, blo, bhi;
        if (!span(true, tlo, thi) || !span(false, blo, bhi)) return true;
        return !(thi < blo - 1e-6 || bhi < tlo - 1e-6);
    }

    EndAlignmentInfo gatherAlignmentInfo(ChainPlacementContext& ctx, int idx, bool i_is_top) {
        EndAlignmentInfo info;
        Node* dummy = i_is_top ? ctx.chains[idx].members.front() : ctx.chains[idx].members.back();
        NodeLayout& dummy_layout = ctx.node_layout.at(dummy);
        Hyperedge* edge = i_is_top ? dummy_layout.target_ports[0].edge : dummy_layout.source_ports[0].edge;

        std::vector<Node*> counterpart_candidates;
        std::vector<AlignCoord> alignment_coords;
        HyperedgePtr original = edge->getOrigin().lock();
        if (i_is_top) {
            for (const auto& src : edge->getSources()) counterpart_candidates.push_back(src.get());
            if (original) {
                for (const auto& tgt : original->getTargets()) {
                    if (tgt->getLayer() != ctx.chains[idx].bottom_layer + 1) continue;
                    for (Port& p : ctx.node_layout.at(tgt.get()).target_ports)
                        if (p.edge->getOrigin().lock() == original) alignment_coords.push_back({ p.x, tgt.get(), &p });
                }
            }
        }
        else {
            for (const auto& tgt : edge->getTargets()) counterpart_candidates.push_back(tgt.get());
            if (original) {
                for (const auto& src : original->getSources()) {
                    if (src->getLayer() != ctx.chains[idx].top_layer - 1) continue;
                    for (Port& p : ctx.node_layout.at(src.get()).source_ports)
                        if (p.edge->getOrigin().lock() == original) alignment_coords.push_back({ p.x, src.get(), &p });
                }
            }
        }

        for (Node* other : counterpart_candidates) {
            auto& other_ports = i_is_top ? ctx.node_layout.at(other).source_ports : ctx.node_layout.at(other).target_ports;
            for (Port& p : other_ports) {
                if (p.edge != edge) continue;
                if (std::abs(dummy_layout.x - p.x) <= other->getWidth() * 0.5) {
                    info.near.push_back({ other, &p });
                }
                else {
                    if (other->isDummy() || alignment_coords.empty()) continue;
                    const AlignCoord* closest = &alignment_coords.front();
                    for (const AlignCoord& c : alignment_coords)
                        if (std::abs(c.x - p.x) < std::abs(closest->x - p.x)) closest = &c;

                    double lo = std::min(closest->x, p.x);
                    double hi = std::max(closest->x, p.x);
                    if (!corridorIsClear(ctx, lo, hi, ctx.chains[idx].top_layer - 1, ctx.chains[idx].bottom_layer + 1)) continue;

                    // Either way the pair is (source port above, target port below).
                    if (i_is_top) info.far.push_back({ lo, hi, other, &p, closest->node, closest->port });
                    else          info.far.push_back({ lo, hi, closest->node, closest->port, other, &p });
                }
            }
        }
        // Closest first. But when the chain's two ends do not overlap (the span
        // of the ports above its top end and that of the ports below its bottom
        // end do not meet, so no stem applies), the port standing most alone on
        // its box side goes first, as in the integer model: lining up with it
        // adds no line to a crowded side. Ties then go to the closest.
        const bool by_isolation = !chainSpansMeet(ctx, idx);
        auto isolation = [&](Node* other, const Port* p) {
            const auto& side = i_is_top ? ctx.node_layout.at(other).source_ports : ctx.node_layout.at(other).target_ports;
            double d = std::numeric_limits<double>::infinity();
            for (const Port& q : side)
                if (&q != p) d = std::min(d, std::abs(q.x - p->x));
            return d;
        };
        std::sort(info.near.begin(), info.near.end(), [&](const auto& a, const auto& b) {
            if (by_isolation) {
                const double ia = isolation(a.first, a.second), ib = isolation(b.first, b.second);
                const bool same = (std::isinf(ia) && std::isinf(ib)) || std::abs(ia - ib) < 1e-6;
                if (!same) return ia > ib;
            }
            return std::abs(dummy_layout.x - a.second->x) < std::abs(dummy_layout.x - b.second->x);
            });
        return info;
    }

    // True iff the per-end logic of resolveChainEnd would settle this end on one
    // of its near candidates without falling back to a partial alignment: a
    // dummy candidate (settles immediately) or a real one inside allowed_space.
    bool endResolvesNearby(ChainPlacementContext& ctx, int idx, bool i_is_top, const EndAlignmentInfo& info) {
        if (info.near.empty()) return false;
        std::vector<Interval> allowed_space = subtractRegions(ctx.sep_window[idx], forbiddenFor(ctx, idx, !i_is_top));
        for (const auto& [other, port] : info.near)
            if (other->isDummy() || insideAny(allowed_space, port->x, true)) return true;
        return false;
    }

    // Recomputes everything derived from real node/port positions for one chain.
    void refreshChainInfo(ChainPlacementContext& ctx, int i) {
        ctx.sep_window[i] = chainSeparationWindow(ctx.chains[i], ctx.layers, ctx.node_layout, ctx.assigners, ctx.block_sep);
        ctx.forbidden_regions[i] = forbiddenRegions(ctx.chains[i], ctx.min_spacing, ctx.assigners);
    }

    // ── Step 1 (pre-pass): align a whole chain through far corridors ─────────
    //
    // Both ends are decided at once. Only tried when neither end can settle on
    // a near candidate (near ones always have priority) and at least one far
    // corridor exists. Each corridor is scored by how far its middle point is
    // from the chain; the closest one(s) win. When several are tied within an
    // epsilon, the target is the middle point of their middle points (for a
    // single winner that is just its own middle point). The whole chain goes
    // to that target -- both ends AlignFull -- if it lies in the chain's
    // allowed space; otherwise nothing is done and both ends are marked None.
    void resolveFarAlignment(ChainPlacementContext& ctx, int idx,
        std::unordered_map<Node*, std::unordered_set<Port*>>& adjusted_src,
        std::unordered_map<Node*, std::unordered_set<Port*>>& adjusted_tgt)
    {
        if (ctx.settled[idx].first != Kind::NotVisited || ctx.settled[idx].second != Kind::NotVisited) return;

        // Earlier far alignments of this same pass may already have moved real ports.
        refreshChainInfo(ctx, idx);

        EndAlignmentInfo top = gatherAlignmentInfo(ctx, idx, true);
        EndAlignmentInfo bottom = gatherAlignmentInfo(ctx, idx, false);
        if (endResolvesNearby(ctx, idx, true, top) || endResolvesNearby(ctx, idx, false, bottom)) return;

        std::vector<FarPair> pairs = top.far;
        pairs.insert(pairs.end(), bottom.far.begin(), bottom.far.end());
        if (pairs.empty()) return;

        constexpr double EPS = 1e-6;
        double chain_x = ctx.node_layout.at(ctx.chains[idx].members.front()).x;

        double best = std::numeric_limits<double>::max();
        for (const FarPair& f : pairs) best = std::min(best, std::abs(f.mid() - chain_x));

        double lowest_tied = std::numeric_limits<double>::max();
        double highest_tied = std::numeric_limits<double>::lowest();
        for (const FarPair& f : pairs) {
            if (std::abs(f.mid() - chain_x) > best + EPS) continue;
            lowest_tied = std::min(lowest_tied, f.mid());
            highest_tied = std::max(highest_tied, f.mid());
        }
        double target = (lowest_tied + highest_tied) * 0.5;

        std::vector<Interval> allowed_space = subtractRegions(ctx.sep_window[idx], ctx.forbidden_regions[idx]);
        if (!insideAny(allowed_space, target, true)) {
            settledSlot(ctx, idx, true) = Kind::None;
            settledSlot(ctx, idx, false) = Kind::None;
            return;
        }

        for (bool is_top : { true, false }) {
            desiredSlot(ctx, idx, is_top) = { { target, target } };
            tieBreakSlot(ctx, idx, is_top) = target;
            settledSlot(ctx, idx, is_top) = Kind::AlignFull;
        }

        // Bring the real ports of every pair whose verified corridor contains the
        // target to it, and note them so the rest of their node's ports can be
        // rearranged afterwards (same bookkeeping as reduceHorizontalJogs).
        for (const FarPair& f : pairs) {
            if (target < f.lo - EPS || target > f.hi + EPS) continue;
            f.top_port->x = target;
            f.bottom_port->x = target;
            adjusted_src[f.top_node].insert(f.top_port);
            adjusted_tgt[f.bottom_node].insert(f.bottom_port);
        }
    }

    // ── Fork stems ─────────────────────────────────────────────────────────────
    //
    // When the chain end is the only port of its hyperedge on its side of the
    // gap and the other side has two or more (a fork), the end wants the middle
    // between the fork's leftmost and rightmost ports: one line descending from
    // the centre of the fork, as the box of a lone root or leaf is centred by
    // centerSingleHyperedgeTerminalNodes. Being under one of the fork's ends
    // instead would only turn its bar into an L, with no jog removed, since
    // the bar stays either way.
    //
    // The middle must lie in the chain's allowed space (its separation window
    // minus the forbidden regions of both ends). When it does not, the end
    // takes the fork's median instead, if that is allowed: under the middle
    // port of a fork with an odd number of ports, halfway between the two
    // central ones otherwise. Half of the fork's lines then leave on each
    // side of the stem, which reads better than lining it up with whichever
    // port happens to be near. Returns false when the end is not a stem or
    // neither point is allowed, so the usual logic decides it.
    bool resolveForkStem(ChainPlacementContext& ctx, int idx, bool i_is_top, Hyperedge* edge) {
        const auto across = i_is_top ? edge->getSources() : edge->getTargets();
        const auto own_side = i_is_top ? edge->getTargets() : edge->getSources();
        if (own_side.size() != 1 || across.size() < 2) return false;

        std::vector<double> fork;
        for (const auto& n : across) {
            const NodeLayout& nl = ctx.node_layout.at(n.get());
            for (const Port& p : i_is_top ? nl.source_ports : nl.target_ports)
                if (p.edge == edge) fork.push_back(p.x);
        }
        if (fork.size() < 2) return false;
        std::sort(fork.begin(), fork.end());
        const double lo = fork.front(), hi = fork.back();
        const double mid = (lo + hi) * 0.5;
        const double median = (fork[(fork.size() - 1) / 2] + fork[fork.size() / 2]) * 0.5;

        // Only when the two ends of the chain's connection overlap: the span
        // of the ports above its top end (the upper span) and that of the
        // ports below its bottom end (the lower span). When they do not, the
        // connection runs sideways from one group to the other, and a stem in
        // the middle of the fork would point away from where the line is
        // going: it looks odd. The usual alignment logic below then decides
        // the end (lining it up with one of the ports).
        {
            Node* other_end = i_is_top ? ctx.chains[idx].members.back() : ctx.chains[idx].members.front();
            const NodeLayout& ol = ctx.node_layout.at(other_end);
            const auto& other_ports = i_is_top ? ol.source_ports : ol.target_ports;
            if (other_ports.empty()) return false;
            Hyperedge* other_edge = other_ports.front().edge;
            double other_lo = std::numeric_limits<double>::max(), other_hi = std::numeric_limits<double>::lowest();
            for (const auto& n : i_is_top ? other_edge->getTargets() : other_edge->getSources()) {
                const NodeLayout& nl = ctx.node_layout.at(n.get());
                for (const Port& p : i_is_top ? nl.target_ports : nl.source_ports) {
                    if (p.edge != other_edge) continue;
                    other_lo = std::min(other_lo, p.x);
                    other_hi = std::max(other_hi, p.x);
                }
            }
            if (other_lo > other_hi) return false;
            if (other_hi < lo - 1e-6 || other_lo > hi + 1e-6) return false;
        }

        // Only a middle the chain can stand at as it is: a wide fork whose
        // middle lies past the chain's neighbours, or in a conflict at either
        // end, is no reason to drag the chain against them.
        const std::vector<Interval> allowed = subtractRegions(ctx.sep_window[idx], ctx.forbidden_regions[idx]);
        double centre;
        if (insideAny(allowed, mid, true)) centre = mid;
        else if (insideAny(allowed, median, true)) centre = median;
        else return false;

        desiredSlot(ctx, idx, i_is_top) = { { centre, centre } };
        tieBreakSlot(ctx, idx, i_is_top) = centre;
        settledSlot(ctx, idx, i_is_top) = Kind::Centre;
        return true;
    }

    // ── Step 1: resolve one end of one chain ─────────────────────────────────
    //
    // Settles settledSlot(ctx, idx, i_is_top) and, in every case except a
    // dummy-vs-dummy alignment miss (see below), desiredSlot/tieBreakSlot too.
    // A plain recursive free function now rather than a std::function lambda --
    // it captures nothing, so ordinary self-recursion by name is all it needs.
    void resolveChainEnd(ChainPlacementContext& ctx, int idx, bool i_is_top) {
        Kind& settled_own = settledSlot(ctx, idx, i_is_top);
        if (settled_own != Kind::NotVisited) return; // End was already visited

        Node* dummy = i_is_top ? ctx.chains[idx].members.front() : ctx.chains[idx].members.back();
        NodeLayout& dummy_layout = ctx.node_layout.at(dummy);
        Hyperedge* edge = i_is_top ? dummy_layout.target_ports[0].edge : dummy_layout.source_ports[0].edge;

        // ── Fork stem: the middle of the fork, before any alignment ──────────
        if (resolveForkStem(ctx, idx, i_is_top, edge)) return;

        // ── Vertical Alignment logic ─────────────────────────────────────────
        //
        // Alignment must still respect the OPPOSITE end's forbidden regions,
        // since both ends share one final x for the whole chain -- a position
        // already doomed to conflict at the other end isn't a real alignment
        // candidate here either. It does NOT need to respect THIS end's own
        // forbidden regions: if the partner is a real node, either
        // reduceHorizontalJogs() will force the alignment or solveConflicts()
        // will handle the conflicting regions; if the partner is a dummy, we do
        // nothing (see below).
        {
            EndAlignmentInfo info = gatherAlignmentInfo(ctx, idx, i_is_top);
            std::vector<std::pair<Node*, Port*>>& candidates = info.near;

            if (!candidates.empty()) {
                std::vector<Interval> allowed_space = subtractRegions(ctx.sep_window[idx], forbiddenFor(ctx, idx, !i_is_top));

                // Walk the candidates closest-first, looking for 
                // the first one that achieves full alignment.
                for (const auto& [other, port_ptr] : candidates) {
                    Port& p = *port_ptr;

                    if (other->isDummy()) {
                        // We won't be aligning dummy nodes because they don't fall under any
                        // of the needed premises. We align ports when:
                        // - Either we have a binary edge and the nodes are sufficiently close
                        // - We have two leftmost or rightmost nodes
                        // None of those conditions are met, because if they did then both
                        // dummies would already be aligned.
                        if (std::abs(dummy_layout.x - p.x) < 1e-6) {
                            // Already aligned, keep the end fixed.
                            desiredSlot(ctx, idx, i_is_top) = { {p.x, p.x} };
                            settled_own = Kind::AlignFull;
                        }
                        else {
                            pushForClarity(ctx, idx, i_is_top);
                            settled_own = Kind::None;
                        }
                        return;
                    }

                    if (insideAny(allowed_space, p.x)) {
                        // Full alignment is possible with this candidate. Before taking
                        // it, look for ties: other real candidates that are also inside
                        // allowed_space and at the same distance from the chain (the list
                        // is sorted by distance, so the scan stops at the first farther one).
                        constexpr double TIE_EPS = 1e-6;
                        double best_dist = std::abs(dummy_layout.x - p.x);
                        std::vector<std::pair<Node*, Port*>> tied;
                        for (const auto& [o, op] : candidates) {
                            if (std::abs(dummy_layout.x - op->x) > best_dist + TIE_EPS) break;
                            if (o->isDummy()) continue;
                            if (insideAny(allowed_space, op->x)) tied.push_back({ o, op });
                        }

                        Node* chosen_node = other;
                        Port* chosen_port = &p;

                        double lowest = std::numeric_limits<double>::max();
                        double highest = std::numeric_limits<double>::lowest();
                        for (const auto& t : tied) {
                            lowest = std::min(lowest, t.second->x);
                            highest = std::max(highest, t.second->x);
                        }

                        if (tied.size() > 1 && highest - lowest > TIE_EPS) {
                            // Genuine tie between different positions: align to the
                            // middle point of the tied alignments if it is allowed.
                            double mid = (lowest + highest) * 0.5;
                            if (insideAny(allowed_space, mid)) {
                                // The chain sits at neither port, so no align_partner is
                                // recorded (unifyChain's counterpart-pulling must not fire).
                                desiredSlot(ctx, idx, i_is_top) = { {mid, mid} };
                                settled_own = Kind::AlignFull;
                                return;
                            }

                            // The middle point is not allowed, so prefer one of the tied
                            // candidates: the one closest to the allowed point nearest to
                            // the middle point (final tie -> the leftmost, to stay deterministic).
                            double q = nearestInAny(allowed_space, mid, dummy_layout.x);
                            for (const auto& t : tied) {
                                double d_new = std::abs(t.second->x - q);
                                double d_cur = std::abs(chosen_port->x - q);
                                if (d_new < d_cur - TIE_EPS ||
                                    (std::abs(d_new - d_cur) <= TIE_EPS && t.second->x < chosen_port->x)) {
                                    chosen_node = t.first;
                                    chosen_port = t.second;
                                }
                            }
                        }

                        desiredSlot(ctx, idx, i_is_top) = { {chosen_port->x, chosen_port->x} };
                        settled_own = Kind::AlignFull;
                        (i_is_top ? ctx.align_partner[idx].first : ctx.align_partner[idx].second) = { chosen_node, chosen_port };
                        return;
                    }
                    // Otherwise: keep looking for a candidate that CAN achieve full
                    // alignment; if none do, fall back to the closest one below.
                }

                // No candidate achieved full alignment: fall back to a partial
                // alignment with the closest one. However, we will first ask the
                // other end of its situation. If it were another partial then it
                // makes no sense to have both ends in a partial align and add a
                // jog when we could have both full alignments and a jog.
                Port& p = *candidates.front().second;

                settled_own = Kind::AlignPartial;
                Kind& settled_other = settledSlot(ctx, idx, !i_is_top);
                if (settled_other == Kind::NotVisited) {
                    resolveChainEnd(ctx, idx, !i_is_top);
                    if (settled_other == Kind::AlignForbiddenMovement || settled_other == Kind::ConflictForbiddenMovement) {
                        // After calling the other end, it has been placed in a forbidden position.
                        // So both ends work independently and we are free to do whatever we please.
                        desiredSlot(ctx, idx, i_is_top) = { {p.x, p.x} };
                        settled_own = Kind::AlignForbiddenMovement;
                        return;
                    }
                }
                else if (settled_other == Kind::AlignPartial) {
                    // The other end (which had to call) also has partial alignment
                    // and since this would lead to two partial alignments and a jog
                    // we will instead replace ours for a full forbidden alignment.
                    // After returning, the other end will update its own kind.
                    desiredSlot(ctx, idx, i_is_top) = { {p.x, p.x} };
                    settled_own = Kind::AlignForbiddenMovement;
                    return;
                }

                double new_x = nearestInAny(allowed_space, p.x, dummy_layout.x);
                desiredSlot(ctx, idx, i_is_top) = { {new_x, new_x} };
                return;
            }
        }

        // ── Conflict Resolution logic ────────────────────────────────────────
        {
            int pair_layer = i_is_top ? ctx.chains[idx].top_layer - 1 : ctx.chains[idx].bottom_layer;
            int scan_layer = i_is_top ? ctx.chains[idx].top_layer - 1 : ctx.chains[idx].bottom_layer + 1;
            PortAssigner* assigner = ctx.assigners[pair_layer];

            std::vector<double> conflicts_x;
            Node* dummy_conflict = nullptr;
            Hyperedge* dummy_edge = nullptr;
            for (const auto& n : ctx.layers.at(scan_layer).nodes) {
                auto& candidate_ports = i_is_top ? ctx.node_layout.at(n.get()).source_ports : ctx.node_layout.at(n.get()).target_ports;
                for (const Port& p : candidate_ports) {
                    bool order_ok = i_is_top ? assigner->edgeOrderedBefore(edge, p.edge)
                        : assigner->edgeOrderedBefore(p.edge, edge);
                    if (std::abs(dummy_layout.x - p.x) < ctx.min_spacing[pair_layer] && order_ok) {
                        if (n->isDummy()) { dummy_conflict = n.get(); dummy_edge = p.edge; }
                        conflicts_x.push_back(p.x);
                    }
                }
                if (dummy_conflict) break; // No more conflicts can occur, so we stop the search
            }

            if (!conflicts_x.empty()) {
                if (dummy_conflict) {
                    // We will move both ports so that the whole conflict is avoided. Some will have to
                    // move right and the other will have to move left. That will be determined by first
                    // the abscisas and then rightmost or leftmost.
                    Node* left; Node* right;
                    if (dummy_layout.x < conflicts_x.front()) { left = dummy; right = dummy_conflict; }
                    else if (dummy_layout.x > conflicts_x.front()) { left = dummy_conflict; right = dummy; }
                    else {
                        // Both share the same x-coordinate, hyperedges will decide the draw
                        if (assigner->isLeftMost(edge, dummy)) { left = dummy_conflict; right = dummy; }
                        else if (assigner->isRightMost(edge, dummy)) { left = dummy; right = dummy_conflict; }
                        else if (assigner->isLeftMost(dummy_edge, dummy_conflict)) { left = dummy; right = dummy_conflict; }
                        else { left = dummy_conflict; right = dummy; }
                    }

                    // Moving both chains. Let m be the middle point of both, the left chain tries
                    // to move to (-infty, m - MIN_VERTICAL_SEP/2] whilst the right chain tries the
                    // analogous [m + MIN_VERTICAL_SEP/2, +infty). dummy_conflict was found via the
                    // OPPOSITE port kind to ours, so it's addressed at its opposite boundary.
                    constexpr double INF = std::numeric_limits<double>::infinity();
                    double m = (dummy_layout.x + conflicts_x.front()) * 0.5;
                    int other_idx = ctx.node_to_chain.at(dummy_conflict);
                    if (left == dummy) {
                        resolveHalfOfDummyConflict(ctx, idx, { -INF, m - MIN_VERTICAL_SEP * 0.5 }, i_is_top);
                        resolveHalfOfDummyConflict(ctx, other_idx, { m + MIN_VERTICAL_SEP * 0.5, INF }, !i_is_top);
                    }
                    else {
                        resolveHalfOfDummyConflict(ctx, other_idx, { -INF, m - MIN_VERTICAL_SEP * 0.5 }, !i_is_top);
                        resolveHalfOfDummyConflict(ctx, idx, { m + MIN_VERTICAL_SEP * 0.5, INF }, i_is_top);
                    }
                    return;
                }

                // No dummy conflict whatsoever, but we have to fix the conflicts with the real nodes.
                auto allowed_whole_space = subtractRegions(ctx.sep_window[idx], ctx.forbidden_regions[idx]);
                if (!allowed_whole_space.empty()) {
                    desiredSlot(ctx, idx, i_is_top) = allowed_whole_space;
                    settled_own = Kind::ConflictFull;

                    // Prefer points keeping an extra MIN_VERTICAL_SEP from both ends of their piece.
                    std::vector<Interval> comfortable;
                    for (const Interval& I : allowed_whole_space)
                        if (I.second - I.first >= 4 * MIN_VERTICAL_SEP)
                            comfortable.push_back({ I.first + 2 * MIN_VERTICAL_SEP, I.second - 2 * MIN_VERTICAL_SEP });

                    if (!comfortable.empty()) {
                        tieBreakSlot(ctx, idx, i_is_top) = nearestInAny(comfortable, dummy_layout.x, dummy_layout.x);
                    }
                    else {
                        // Every piece is narrow: aim for the middle of the piece nearest the chain,
                        // which is the point with the most clearance there.
                        double edge_point = nearestInAny(allowed_whole_space, dummy_layout.x, dummy_layout.x);
                        for (const Interval& I : allowed_whole_space) {
                            if (edge_point >= I.first && edge_point <= I.second) {
                                tieBreakSlot(ctx, idx, i_is_top) = (I.first + I.second) * 0.5;
                                break;
                            }
                        }
                    }
                    return;
                }

                auto allowed_own_space = subtractRegions(ctx.sep_window[idx], forbiddenFor(ctx, idx, i_is_top));
                if (!allowed_own_space.empty()) {
                    // There is allowed space to move our dummy end to and avoid all conflicts.
                    // In any case, we will try to move the dummy to the closest point possible
                    // that respects the spacing.
                    double new_x = nearestInAny(allowed_own_space, dummy_layout.x, dummy_layout.x);
                    desiredSlot(ctx, idx, i_is_top) = { { new_x, new_x } };
                    settled_own = Kind::ConflictForbiddenMovement;
                    return;
                }

                // There is no space that wouldn't cause any conflict, so we will place
                // the dummy port more symmetrically to its current conflicts.
                if (conflicts_x.size() == 2) {
                    double middle = (conflicts_x.front() + conflicts_x.back()) * 0.5;
                    desiredSlot(ctx, idx, i_is_top) = { { middle, middle } };
                    settled_own = insideAny(forbiddenFor(ctx, idx, !i_is_top), middle, false)
                        ? Kind::ConflictForbiddenMovement : Kind::ConflictPartial;
                }
                // else: just one conflict (not possible) because allowed_own_space is empty.
                return;
            }
        }

        // If no vertical alignments or conflicts, then push for clarity.
        pushForClarity(ctx, idx, i_is_top);
        settled_own = Kind::None;
    }

} // namespace port_assignment_internal

// ============================================================================
// placeDummyChains, step 2: one final position per chain from what its two
// ends want (unifyChain, repositionChain), and the pass itself.
// ============================================================================

namespace port_assignment_internal {

    using namespace hypergraph_logic;

    // ── Step 2: unify one chain's two ends into a single final position ─────
    //
    // The priority between the two ends is entirely captured by Kind's
    // declared enum order (ConflictFull > ConflictPartial > ... > None):
    // whichever end has the lower ordinal wins whenever they can't share
    // a position. The only two exceptions, both symmetric by nature:
    //   - A ForbiddenMovement end is already a forced, final position -- it
    //     never yields further, so it jogs against anything rather than
    //     being overridden.
    //   - Two ends of the identical Kind are peers, neither of which should
    //     be discarded in favour of the other, so they jog too -- except
    //     None vs None, whose "desire" is purely cosmetic (Tier 5) on both
    //     sides, so there's no reason to force a jog between two cosmetic
    //     preferences that simply don't overlap.
    void repositionChain(ChainPlacementContext& ctx, int idx, double top_x, double bottom_x) {
        // Never closer than the block separation to the boxes beside the chain,
        // as they stand now (unifyChain refreshes the window first).
        const Interval& window = ctx.sep_window[idx];
        // No x is clear of the chain's neighbours in every layer it crosses
        // (Brandes-Köpf had to bend it, where long edges' inner segments
        // cross): a straight chain anywhere would pass one of them and break
        // the layer's order. It is left as Brandes-Köpf placed it.
        if (window.first > window.second) return;
        top_x = std::clamp(top_x, window.first, window.second);
        bottom_x = std::clamp(bottom_x, window.first, window.second);
        int size = static_cast<int>(ctx.chains[idx].members.size());
        for (int i = 0; i < size; i++) {
            NodeLayout& nl = ctx.node_layout.at(ctx.chains[idx].members[i]);
            if (i < size / 2) {
                nl.source_ports[0].x = top_x;
                nl.target_ports[0].x = top_x;
                nl.x = top_x;
            }
            else if (i > size / 2) {
                nl.source_ports[0].x = bottom_x;
                nl.target_ports[0].x = bottom_x;
                nl.x = bottom_x;
            }
            else {
                nl.source_ports[0].x = bottom_x;
                nl.target_ports[0].x = top_x;
                nl.x = (bottom_x + top_x) * 0.5;
            }
        }
    }

    // Range of x over which a real node's box can slide without breaking
    // the block separation against its immediate neighbours in the layer.
    Interval realNodeMovableRange(ChainPlacementContext& ctx, int layer, int pos) {
        const auto& nodes = ctx.layers.at(layer).nodes;
        int k = static_cast<int>(nodes.size());

        double low = std::numeric_limits<double>::lowest();
        double high = std::numeric_limits<double>::max();
        if (pos > 0) {
            Node* l = nodes[pos - 1].get();
            double wl = l->getWidth();
            low = ctx.node_layout.at(l).x + (wl + nodes[pos]->getWidth()) * 0.5 + ctx.block_sep;
        }
        if (pos < k - 1) {
            Node* r = nodes[pos + 1].get();
            double wr = r->getWidth();
            high = ctx.node_layout.at(r).x - (wr + nodes[pos]->getWidth()) * 0.5 - ctx.block_sep;
        }
        return { low, high };
    }

    // Both ends of the chain are AlignFull against different real nodes. If those
    // nodes are free to move (top: no parents and a single source port; bottom: no
    // children and a single target port), try to move their boxes so that both line
    // up with the chain on one x. Returns false when nothing could be done.
    bool tryMoveAlignedNodes(ChainPlacementContext& ctx, int i, double top_x, double bottom_x) {
        Node* top_node = ctx.align_partner[i].first.node;
        Node* bottom_node = ctx.align_partner[i].second.node;
        NodeLayout& top_nl = ctx.node_layout.at(top_node);
        NodeLayout& bottom_nl = ctx.node_layout.at(bottom_node);

        int top_layer = ctx.chains[i].top_layer - 1;
        int bottom_layer = ctx.chains[i].bottom_layer + 1;
        int top_pos = ctx.assigners[top_layer]->positionInLayer(top_node, true);
        int bottom_pos = ctx.assigners[ctx.chains[i].bottom_layer]->positionInLayer(bottom_node, false);

        bool top_movable = top_pos >= 0 && top_node->getParents().empty() && top_nl.source_ports.size() == 1;
        bool bottom_movable = bottom_pos >= 0 && bottom_node->getChildren().empty() && bottom_nl.target_ports.size() == 1;
        if (!top_movable && !bottom_movable) return false;

        // An end that cannot move stays pinned where it is, so if only one end is
        // movable the only feasible position is the one the other end dictates.
        Interval top_range = top_movable ? realNodeMovableRange(ctx, top_layer, top_pos) : Interval{ top_x, top_x };
        Interval bottom_range = bottom_movable ? realNodeMovableRange(ctx, bottom_layer, bottom_pos) : Interval{ bottom_x, bottom_x };

        std::vector<Interval> feasible = subtractRegions(ctx.sep_window[i], ctx.forbidden_regions[i]);
        feasible = intersectWithInterval(feasible, top_range);
        feasible = intersectWithInterval(feasible, bottom_range);
        feasible = intersectWithInterval(feasible, { std::min(top_x, bottom_x), std::max(top_x, bottom_x) });
        if (feasible.empty()) return false;

        // Closest feasible point to the middle: when it can't be reached exactly,
        // one box simply ends up moving more than the other.
        double mid = (top_x + bottom_x) * 0.5;
        double target = nearestInAny(feasible, mid, mid);

        if (top_movable) { top_nl.x = target; top_nl.source_ports[0].x = target; }
        if (bottom_movable) { bottom_nl.x = target; bottom_nl.target_ports[0].x = target; }

        repositionChain(ctx, i, target, target);
        return true;
    }

    // Rearranges the free ports of every node that had ports moved (the moved ones
    // stay fixed) and folds the resulting spacing into ctx.min_spacing.
    void redistributeAdjustedPorts(ChainPlacementContext& ctx,
        std::unordered_map<Node*, std::unordered_set<Port*>>& adjusted_src,
        std::unordered_map<Node*, std::unordered_set<Port*>>& adjusted_tgt)
    {
        for (auto& [node, fixed] : adjusted_src) {
            NodeLayout& nl = ctx.node_layout.at(node);
            int pair_layer = node->getLayer();
            double spacing = ctx.assigners[pair_layer]->redistributePorts(nl.source_ports, fixed, nl.x, node->getWidth());
            ctx.min_spacing[pair_layer] = std::min(ctx.min_spacing[pair_layer], spacing);
        }
        for (auto& [node, fixed] : adjusted_tgt) {
            NodeLayout& nl = ctx.node_layout.at(node);
            int pair_layer = node->getLayer() - 1;
            double spacing = ctx.assigners[pair_layer]->redistributePorts(nl.target_ports, fixed, nl.x, node->getWidth());
            ctx.min_spacing[pair_layer] = std::min(ctx.min_spacing[pair_layer], spacing);
        }
    }

    void unifyChain(ChainPlacementContext& ctx, int i,
        std::unordered_map<Node*, std::unordered_set<Port*>>& adjusted_src,
        std::unordered_map<Node*, std::unordered_set<Port*>>& adjusted_tgt) {
        double chain_x = ctx.node_layout.at(ctx.chains[i].members.front()).x;
        Kind top = ctx.settled[i].first, bottom = ctx.settled[i].second;

        // Chains unified before this one may have moved right next to it since
        // its window was computed (two neighbours each moving towards the
        // other, both from where the other used to be): the window is taken
        // again from the layers as they are now.
        ctx.sep_window[i] = chainSeparationWindow(ctx.chains[i], ctx.layers, ctx.node_layout, ctx.assigners, ctx.block_sep);

        if (top == Kind::None && bottom == Kind::None) {
            double target = solveBothEndsNone(ctx, i);
            repositionChain(ctx, i, target, target);
            return;
        }

        auto intersection = intersectIntervalFamilies(ctx.desired_x[i].first, ctx.desired_x[i].second);
        if (!intersection.empty()) {
            double target = nearestInAny(intersection, (ctx.tie_break_x[i].first + ctx.tie_break_x[i].second) * 0.5, chain_x);
            repositionChain(ctx, i, target, target);
            return;
        }

        // Both ends are fork stems with different middles, the upper fork's
        // and the lower fork's. Standing between them would centre neither,
        // so the chain takes one: the most feasible, that is, the one still
        // allowed now that other chains have been placed and, if both are,
        // the one nearer to where the chain is. If neither is allowed any
        // more, the allowed point nearest to the nearer middle.
        if (top == Kind::Centre && bottom == Kind::Centre) {
            const double upper = ctx.tie_break_x[i].first, lower = ctx.tie_break_x[i].second;
            const double nearer = std::abs(upper - chain_x) <= std::abs(lower - chain_x) ? upper : lower;
            const double farther = nearer == upper ? lower : upper;
            std::vector<Interval> allowed = subtractRegions(ctx.sep_window[i], ctx.forbidden_regions[i]);
            double target = nearer;
            if (!allowed.empty() && !insideAny(allowed, nearer, true))
                target = insideAny(allowed, farther, true) ? farther : nearestInAny(allowed, nearer, chain_x);
            repositionChain(ctx, i, target, target);
            return;
        }

        // One end is a fork's stem and the other wants an alignment that removes
        // no jog: that end's hyperedge has more than one source or target in its
        // gap, so its bar stays whether or not the chain lines up with one of
        // its ports. The middle of the fork wins. An alignment of a one-source
        // one-target hyperedge (a straight line instead of a jog) still beats
        // it, through the Kind order below.
        auto removesNoJog = [&](bool is_top, Kind k) {
            if (k != Kind::AlignFull && k != Kind::AlignPartial) return false;
            const NodeLayout& nl = ctx.node_layout.at(is_top ? ctx.chains[i].members.front() : ctx.chains[i].members.back());
            Hyperedge* e = is_top ? nl.target_ports.front().edge : nl.source_ports.front().edge;
            return e->getSources().size() != 1 || e->getTargets().size() != 1;
        };
        if ((top == Kind::Centre && removesNoJog(false, bottom)) || (bottom == Kind::Centre && removesNoJog(true, top))) {
            const bool centre_top = top == Kind::Centre;
            const double target = nearestInAny(centre_top ? ctx.desired_x[i].first : ctx.desired_x[i].second,
                centre_top ? ctx.tie_break_x[i].first : ctx.tie_break_x[i].second, chain_x);
            repositionChain(ctx, i, target, target);
            return;
        }

        // Both ends achieved full alignment individually, but with different
        // targets, so the chain would otherwise have to jog between them.
        // Before accepting that, check whether the wider corridor between
        // the two counterparts is genuinely empty -- if so we can do better
        // than the chain alone: pull BOTH counterpart ports together to
        // their midpoint too, straightening the whole assembly across
        // non-adjacent layers, not just the chain's own interior.
        if (top == Kind::AlignFull && bottom == Kind::AlignFull &&
            ctx.align_partner[i].first.node && ctx.align_partner[i].second.node)
        {
            // Full alignments desired_x are just single-point degenerate intervals.
            double top_x = ctx.desired_x[i].first.front().first;
            double bottom_x = ctx.desired_x[i].second.front().first;
            double lo = std::min(top_x, bottom_x);
            double hi = std::max(top_x, bottom_x);

            int top_neighbor_layer = ctx.chains[i].top_layer - 1;
            int bottom_neighbor_layer = ctx.chains[i].bottom_layer + 1;

            Node* top_node = ctx.align_partner[i].first.node;
            Node* bottom_node = ctx.align_partner[i].second.node;
            Port* top_port = ctx.align_partner[i].first.port;
            Port* bottom_port = ctx.align_partner[i].second.port;

            // First choice: move the real boxes themselves when they are free to.
            if (tryMoveAlignedNodes(ctx, i, top_x, bottom_x)) return;

            // Only where the chain itself can stand at the midpoint (inside its
            // window): repositionChain would otherwise leave the chain where it
            // is (or clamp it elsewhere), and the two ports would jog to it.
            const Interval& window = ctx.sep_window[i];
            const double mid_x = (top_x + bottom_x) * 0.5;
            if (window.first <= mid_x && mid_x <= window.second &&
                corridorIsClear(ctx, lo, hi, top_neighbor_layer, bottom_neighbor_layer))
            {
                // Otherwise: current behaviour, pull both ports to the midpoint. They are now
                // fully aligned, so they are recorded as fixed; the rest of their nodes' ports
                // are rearranged once, at the very end of placeDummyChains.
                double mid = mid_x;
                top_port->x = mid;
                bottom_port->x = mid;
                adjusted_src[top_node].insert(top_port);
                adjusted_tgt[bottom_node].insert(bottom_port);

                repositionChain(ctx, i, mid, mid);
                return;
            }
        }

        if (isForbiddenMovement(top) || isForbiddenMovement(bottom) || top == bottom) {
            double top_x = nearestInAny(ctx.desired_x[i].first, ctx.tie_break_x[i].first, ctx.tie_break_x[i].first);
            double bottom_x = nearestInAny(ctx.desired_x[i].second, ctx.tie_break_x[i].second, ctx.tie_break_x[i].second);
            repositionChain(ctx, i, top_x, bottom_x);
        }
        else {
            bool top_wins = static_cast<int>(top) < static_cast<int>(bottom);
            double target = top_wins ? nearestInAny(ctx.desired_x[i].first, ctx.tie_break_x[i].first, chain_x)
                : nearestInAny(ctx.desired_x[i].second, ctx.tie_break_x[i].second, chain_x);
            repositionChain(ctx, i, target, target);
        }
    }

} // namespace port_assignment_internal

namespace hypergraph_logic {
    using namespace port_assignment_internal;

    // ── placeDummyChains ─────────────────────────────────────────────────
    //
    // It finds a better placing for dummy chains so that vertical alignment
    // is performed or conflicts are solved before being encountered by the
    // other part.
    //
    //   Step 1: Resolve every chain's end status.
    //   Step 2: Unify every end's desire to the whole dummy chain.
    //
    void GraphicalHypergraph::placeDummyChains(std::vector<port_assignment_internal::PortAssigner*>& assigners,
        std::vector<double>& min_spacing) {
        using namespace port_assignment_internal;

        std::vector<DummyChain> chains = findDummyChains(layers_);
        if (chains.empty()) return;

        ChainPlacementContext ctx{ layers_, node_layout_, assigners, min_spacing, std::move(chains),
            layout_settings_.block_sep };
        int n = static_cast<int>(ctx.chains.size());

        for (int i = 0; i < n; ++i)
            for (Node* m : ctx.chains[i].members) ctx.node_to_chain[m] = i;

        ctx.sep_window.resize(n);
        ctx.forbidden_regions.resize(n);
        ctx.settled.assign(n, { Kind::NotVisited, Kind::NotVisited }); // {top, bottom}
        ctx.desired_x.resize(n);
        ctx.tie_break_x.resize(n);
        ctx.align_partner.resize(n);

        for (int i = 0; i < n; ++i) {
            double chain_x = ctx.node_layout.at(ctx.chains[i].members.front()).x;
            ctx.desired_x[i] = { { { chain_x, chain_x } }, { { chain_x, chain_x } } }; // default: no change needed yet
            ctx.tie_break_x[i] = { chain_x, chain_x };
            refreshChainInfo(ctx, i);
        }

        // ── Step 1a: far alignments first, for every chain ────────────────
        // resolveFarAlignment already checks that neither end could settle on a
        // near alignment, so running it for all chains up front is safe.
        std::unordered_map<Node*, std::unordered_set<Port*>> adjusted_src;
        std::unordered_map<Node*, std::unordered_set<Port*>> adjusted_tgt;
        for (int i = 0; i < n; ++i)
            resolveFarAlignment(ctx, i, adjusted_src, adjusted_tgt);
        // Rearrange the free ports of every node that had ports moved, then refresh
        // everything derived from port positions before any chain end is resolved.
        redistributeAdjustedPorts(ctx, adjusted_src, adjusted_tgt);

        for (int i = 0; i < n; ++i)
            refreshChainInfo(ctx, i);

        // ── Step 1b: everything else, per chain end ───────────────────────
        // Chains settled above are skipped by resolveChainEnd's own early return.
        for (int i = 0; i < n; ++i) {
            resolveChainEnd(ctx, i, true);
            resolveChainEnd(ctx, i, false);
        }

        // ── Step 2: Unify every end's desire into the whole dummy chain ────
        for (int i = 0; i < n; ++i)
            unifyChain(ctx, i, adjusted_src, adjusted_tgt);

        // Any real port a chain end ended up exactly aligned with must stay where it is.
        for (int i = 0; i < n; ++i) {
            auto& [top_p, bottom_p] = ctx.align_partner[i];
            double top_end_x = ctx.node_layout.at(ctx.chains[i].members.front()).target_ports[0].x;
            double bottom_end_x = ctx.node_layout.at(ctx.chains[i].members.back()).source_ports[0].x;
            if (top_p.node && std::abs(top_p.port->x - top_end_x) < 1e-6)
                adjusted_src[top_p.node].insert(top_p.port);
            if (bottom_p.node && std::abs(bottom_p.port->x - bottom_end_x) < 1e-6)
                adjusted_tgt[bottom_p.node].insert(bottom_p.port);
        }
        redistributeAdjustedPorts(ctx, adjusted_src, adjusted_tgt);

        min_spacing = std::move(ctx.min_spacing);
    }

} // namespace hypergraph_logic
