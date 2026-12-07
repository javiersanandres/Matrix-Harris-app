#pragma once

// ============================================================================
// PortAssignmentInternal.h
//
// What the files of src/portAssignment share: the fan and dummy-chain types,
// the interval helpers and the declarations of the helpers used by more than
// one of them. Private to the port assignment (not under include/).
//
//   gapPorts.cpp        the ports of one layer gap (PortAssigner): set-up, port
//                       order and spacing, reduceHorizontalJogs,
//                       solveVerticalOverlaps (and the re-spread after it)
//   chains.cpp          dummy chains: finding them, windows, forbidden regions;
//                       placeDummyChains (what each end wants, then one
//                       position per chain)
//   postprocessing.cpp  recentreNodesUnderPorts, straightenSingleLinkChains,
//                       centerSingleHyperedgeTerminalNodes, fans (findFan) and
//                       restoreFanSymmetry
// ============================================================================

#include "PortAssignment.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace port_assignment_internal {

    using namespace hypergraph_logic;

    // ── Interval helpers ──────────────────────────────────────────────────────
    //
    // A chain's feasible x-range is a sorted list of disjoint [lo, hi] pieces:
    // the node-separation window with every "conflicting region" (a real port's
    // [-min_sep, +min_sep] buffer) punched out of it.

    using Interval = std::pair<double, double>;

    inline std::vector<Interval> normalize(std::vector<Interval> v, bool closed) {
        v.erase(std::remove_if(v.begin(), v.end(),
            [closed](const Interval& x) { return closed ? x.first > x.second : x.first >= x.second; }), v.end());
        std::sort(v.begin(), v.end());
        std::vector<Interval> out;
        for (const auto& x : v)
            if (!out.empty() && (closed ? x.first <= out.back().second : x.first < out.back().second))
                out.back().second = std::max(out.back().second, x.second);
            else
                out.push_back(x);
        return out;
    }

    inline std::vector<Interval> subtractRegions(Interval window, std::vector<Interval> forbidden) {
        std::vector<Interval> result;
        if (window.first > window.second) return result;
        double cursor = window.first;
        for (const auto& [flo, fhi] : normalize(std::move(forbidden), false)) {
            if (fhi <= window.first) continue;
            if (flo >= window.second) break;
            if (flo >= cursor) result.push_back({ cursor, flo });
            cursor = fhi;
        }
        if (cursor <= window.second) result.push_back({ cursor, window.second });
        return result;
    }

    inline bool insideAny(const std::vector<Interval>& intervals, double x, bool closed = true) {
        for (auto& [lo, hi] : intervals)
            if (closed ? (x >= lo && x <= hi) : (x > lo && x < hi)) return true;
        return false;
    }

    inline double nearestInAny(const std::vector<Interval>& intervals, double x, double tie_break) {
        double best = x, best_d = std::numeric_limits<double>::max();
        for (auto& [lo, hi] : intervals) {
            double cand = std::clamp(x, lo, hi);
            double d = std::abs(cand - x);
            if (d < best_d) { best_d = d; best = cand; }
            else if (d == best_d) {
                if (std::abs(cand - tie_break) < std::abs(best - tie_break)) best = cand;
            }
        }
        return best;
    }

    inline std::vector<Interval> intersectWithInterval(const std::vector<Interval>& regions, Interval bound) {
        std::vector<Interval> result;
        for (const auto& [lo, hi] : regions) {
            double clo = std::max(lo, bound.first);
            double chi = std::min(hi, bound.second);
            if (clo <= chi) result.push_back({ clo, chi });
        }
        return result;
    }

    inline std::vector<Interval> intersectIntervalFamilies(const std::vector<Interval>& family_1, const std::vector<Interval>& family_2) {
        std::vector<Interval> result;

        std::vector<Interval> f1 = normalize(family_1, true);
        std::vector<Interval> f2 = normalize(family_2, true);

        size_t k = 0, l = 0;
        while (k < f1.size() && l < f2.size()) {
            double lo = std::max(f1[k].first, f2[l].first);
            double hi = std::min(f1[k].second, f2[l].second);
            if (lo <= hi) result.push_back({ lo, hi }); // closed intervals: touching at a point still counts

            // Whichever piece ends first can't overlap anything further along in
            // the other family either, so it's the one that advances.
            if (f1[k].second < f2[l].second) ++k;
            else ++l;
        }

        return result;
    }

    // Least distance between the centres of two neighbours of a layer, while
    // the greedy moves things: half their widths plus the block separation,
    // except between two dummies, which are lines, not boxes: their own widths
    // and at least MIN_VERTICAL_SEP keep them apart, as in the integer model
    // (PortModel::layerSep). Brandes-Köpf keeps the block separation for all.
    inline double neighbourSep(const Node* a, const Node* b, double block_sep) {
        const double half_widths = (a->getWidth() + b->getWidth()) * 0.5;
        if (a->isDummy() && b->isDummy()) return std::max(half_widths, MIN_VERTICAL_SEP);
        return half_widths + block_sep;
    }

    // ── Fans (postprocessing.cpp) ─────────────────────────────────────────────────────
    struct FanLine { Port* own; Node* partner; Port* across; bool held = false; };
    bool fanCandidate(Node* box, bool bottom, const LayerData& partner_layer,
        std::unordered_map<Node*, NodeLayout>& node_layout, std::vector<FanLine>& fan, double& lo_x, double& hi_x,
        bool require_inside = true);
    bool findFan(Node* box, bool bottom, const LayerData& box_layer, const LayerData& partner_layer,
        std::unordered_map<Node*, NodeLayout>& node_layout, double block_sep, std::vector<FanLine>& fan);
    bool fanPairFree(const FanLine& a, const FanLine& b);
    bool fanLineAligned(const FanLine& line);

    // ── Dummy chains (chains.cpp) ────────────────────────────────────
    struct DummyChain {
        std::vector<Node*> members;   // top (shallowest) -> bottom (deepest)
        int top_layer = -1;
        int bottom_layer = -1;
    };
    bool isChainLink(Node* a, Node* b);
    std::vector<DummyChain> findDummyChains(const std::map<int, LayerData>& layers);
    std::pair<PortAssigner*, bool> assignerForLayer(int layer,
        const std::vector<PortAssigner*>& assigners);
    Interval memberLayerWindow(const LayerData& data, int idx,
        std::unordered_map<Node*, NodeLayout>& node_layout, double block_sep);
    Interval chainSeparationWindow(const DummyChain& chain,
        const std::map<int, LayerData>& layers,
        std::unordered_map<Node*, NodeLayout>& node_layout,
        const std::vector<PortAssigner*>& assigners, double block_sep);
    std::vector<Interval> topForbiddenRegions(const DummyChain& chain,
        double min_sep, const std::vector<PortAssigner*>& assigners);
    std::vector<Interval> bottomForbiddenRegions(const DummyChain& chain,
        double min_sep, const std::vector<PortAssigner*>& assigners);
    std::vector<Interval> forbiddenRegions(const DummyChain& chain,
        std::vector<double> min_spacing, const std::vector<PortAssigner*>& assigners);

    // ── Per-boundary desire ───────────────────────────────────────────────────
    // Centre: the end is the stem of a fork (the only port of its hyperedge on
    // its side of the gap, with two or more on the other) and wants the
    // middle of the fork, so the line comes out of the fork's centre rather
    // than from one of its ends (see resolveForkStem).
    enum class Kind { ConflictFull, ConflictPartial, ConflictForbiddenMovement, AlignFull, AlignPartial, AlignForbiddenMovement, Centre, None, NotVisited };

    // ============================================================================
    // Dummy chain placement
    //
    // Every function below is part of one pass: decide, for every chain end, a
    // Kind and a desired_x range (resolveChainEnd and its helpers), then unify
    // each chain's two ends into one final x (unifyChain and its helpers). They
    // all read and write the same dozen-odd pieces of per-run state, so rather
    // than have each be a lambda capturing the whole local scope by reference,
    // they're ordinary free functions taking one shared context.
    // ============================================================================

    struct ChainPlacementContext {
        const std::map<int, LayerData>& layers;
        std::unordered_map<Node*, NodeLayout>& node_layout;
        const std::vector<PortAssigner*>& assigners;
        std::vector<double> min_spacing;

        std::vector<DummyChain> chains;
        double block_sep; // LayoutSettings::block_sep of the graph
        std::unordered_map<Node*, int> node_to_chain;

        std::vector<Interval> sep_window;
        std::vector<std::vector<Interval>> forbidden_regions;
        std::vector<std::pair<Kind, Kind>> settled;                                     // {top, bottom}
        std::vector<std::pair<std::vector<Interval>, std::vector<Interval>>> desired_x; // {top, bottom}
        std::vector<std::pair<double, double>> tie_break_x;                             // {top, bottom}

        // Records which real node/port a chain's end actually achieved
        // AlignFull against, so unifyChain can, when BOTH ends are AlignFull,
        // try pulling both counterparts together too.
        // Left at {nullptr, nullptr} for every other Kind.
        struct AlignPartner { Node* node = nullptr; Port* port = nullptr; };
        std::vector<std::pair<AlignPartner, AlignPartner>> align_partner;               // {top, bottom}
    };

    // ── Slot accessors ─────────────────────────────────────────────────────────
    inline Kind& settledSlot(ChainPlacementContext& ctx, int i, bool top) { return top ? ctx.settled[i].first : ctx.settled[i].second; }
    inline std::vector<Interval>& desiredSlot(ChainPlacementContext& ctx, int i, bool top) { return top ? ctx.desired_x[i].first : ctx.desired_x[i].second; }
    inline double& tieBreakSlot(ChainPlacementContext& ctx, int i, bool top) { return top ? ctx.tie_break_x[i].first : ctx.tie_break_x[i].second; }

    // ── Chain ends and unification (chains.cpp) ─────────
    std::vector<Interval> forbiddenFor(ChainPlacementContext& ctx, int i, bool is_top);
    bool isForbiddenMovement(Kind k);
    void pushForClarity(ChainPlacementContext& ctx, int idx, bool i_is_top);
    double solveBothEndsNone(ChainPlacementContext& ctx, int idx);
    void resolveHalfOfDummyConflict(ChainPlacementContext& ctx, int chain_idx, Interval interval, bool is_top);
    bool corridorIsClear(ChainPlacementContext& ctx, double lo, double hi,
        int top_layer, int bottom_layer);
    bool chainSpansMeet(ChainPlacementContext& ctx, int idx);
    void refreshChainInfo(ChainPlacementContext& ctx, int i);
    void resolveFarAlignment(ChainPlacementContext& ctx, int idx,
        std::unordered_map<Node*, std::unordered_set<Port*>>& adjusted_src,
        std::unordered_map<Node*, std::unordered_set<Port*>>& adjusted_tgt);
    bool resolveForkStem(ChainPlacementContext& ctx, int idx, bool i_is_top, Hyperedge* edge);
    void resolveChainEnd(ChainPlacementContext& ctx, int idx, bool i_is_top);
    void repositionChain(ChainPlacementContext& ctx, int idx, double top_x, double bottom_x);
    Interval realNodeMovableRange(ChainPlacementContext& ctx, int layer, int pos);
    bool tryMoveAlignedNodes(ChainPlacementContext& ctx, int i, double top_x, double bottom_x);
    void redistributeAdjustedPorts(ChainPlacementContext& ctx,
        std::unordered_map<Node*, std::unordered_set<Port*>>& adjusted_src,
        std::unordered_map<Node*, std::unordered_set<Port*>>& adjusted_tgt);
    void unifyChain(ChainPlacementContext& ctx, int i,
        std::unordered_map<Node*, std::unordered_set<Port*>>& adjusted_src,
        std::unordered_map<Node*, std::unordered_set<Port*>>& adjusted_tgt);

} // namespace port_assignment_internal
