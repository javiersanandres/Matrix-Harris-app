// ============================================================================
// gapPorts.cpp
//
// The ports of one layer gap (PortAssigner): set-up, port order and even
// spacing; lining up nearly vertical pairs (reduceHorizontalJogs); and keeping
// vertical segments apart (solveVerticalOverlaps, with the re-spread after it).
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
// PortAssigner, one per layer gap: lookups, the order of the ports on every
// box side (crossing minimisation) and their even spacing (buildPorts,
// redistributePorts).
// ============================================================================

namespace port_assignment_internal {

    using namespace hypergraph_logic;

    // ── PortAssigner: construction ────────────────────────────────────────────────

    PortAssigner::PortAssigner(int layer,
        const std::map<int, LayerData>& layers,
        std::unordered_map<Node*, NodeLayout>& node_layout,
        double block_sep)
        : layer_(layer)
        , block_sep_(block_sep)
        , upper_(layers.at(layer))
        , lower_(layers.at(layer + 1))
        , node_layout_(node_layout)
    {
        buildEdgeLookups();
        for (int i = 0; i < static_cast<int>(upper_.nodes.size()); ++i)
            upper_pos_[upper_.nodes[i].get()] = i;
        for (int i = 0; i < static_cast<int>(lower_.nodes.size()); ++i)
            lower_pos_[lower_.nodes[i].get()] = i;
    }

    // ── Lookup-table construction ─────────────────────────────────────────────────
    //
    // For each outgoing edge in the upper layer we record:
    //   - the leftmost and rightmost incident node(s) by x-coordinate, and
    //   - a rank index ordered by descending y-coordinate (lower index = higher).
    //
    // Both maps allow ties: if two nodes share the same x, both appear in the list.
    // This is because a target and a source can be perfectly aligned, so both are
    // lefmost and rightmost at the same time.
    void PortAssigner::buildEdgeLookups() {
        int counter = 0;
        for (const auto& edge : upper_.outgoing_edges) {
            Hyperedge* e = edge.get();
            leftmost_nodes_[e] = {};
            rightmost_nodes_[e] = {};
            for (const auto& src : edge->getSources())
                updateExtremesForNode(e, src.get());
            for (const auto& tgt : edge->getTargets())
                updateExtremesForNode(e, tgt.get());
            hyperedge_order_[e] = counter++;
        }
    }

    void PortAssigner::updateExtremesForNode(Hyperedge* edge, Node* node) {
        double x = node_layout_.at(node).x;

        auto& lv = leftmost_nodes_[edge];
        if (lv.empty() || x < node_layout_.at(lv[0]).x) lv = { node };
        else if (x == node_layout_.at(lv[0]).x)  lv.push_back(node);

        auto& rv = rightmost_nodes_[edge];
        if (rv.empty() || x > node_layout_.at(rv[0]).x) rv = { node };
        else if (x == node_layout_.at(rv[0]).x)  rv.push_back(node);
    }

    // pos(node, edge) function in the aforementioned paper.
    //   0 -> leftmost  (minimum x among all sources and targets)
    //   2 -> rightmost (maximum x among all sources and targets)
    //   1 -> anywhere in between
    int PortAssigner::nodePositionInEdge(Hyperedge* edge, Node* node) const {
        const auto& lv = leftmost_nodes_.at(edge);
        if (std::find(lv.begin(), lv.end(), node) != lv.end()) return 0;
        const auto& rv = rightmost_nodes_.at(edge);
        if (std::find(rv.begin(), rv.end(), node) != rv.end()) return 2;
        return 1;
    }

    // ── Node-position lookup ─────────────────────────────────────────────────────
    //
    // O(1) index of 'node' within its own layer's node list, backed by the
    // tables built once at construction (upper_pos_/lower_pos_) instead of a
    // linear scan over upper_.nodes/lower_.nodes.
    int PortAssigner::positionInLayer(Node* node, bool is_upper) const {
        const auto& pos_map = is_upper ? upper_pos_ : lower_pos_;
        auto it = pos_map.find(node);
        return it != pos_map.end() ? it->second : -1;
    }

    bool PortAssigner::edgeOrderedBefore(Hyperedge* a, Hyperedge* b) const {
        return hyperedge_order_.at(a) < hyperedge_order_.at(b);
    }


    bool PortAssigner::isLeftMost(Hyperedge* a, Node* n) const {
        auto it = leftmost_nodes_.find(a);
        if (it == leftmost_nodes_.end()) return false;
        for (const auto& node : it->second) {
            if (node == n) return true;
        }
        return false;
    }

    bool PortAssigner::isRightMost(Hyperedge* a, Node* n) const {
        auto it = rightmost_nodes_.find(a);
        if (it == rightmost_nodes_.end()) return false;
        for (const auto& node : it->second) {
            if (node == n) return true;
        }
        return false;
    }


    // ── Cross-boundary port search ────────────────────────────────────────────────
    //
    // Finds the port matching 'edge' on the named side of this pair -- used by
    // a dummy chain to find whoever owns the port immediately above (source,
    // on upper_) or below (target, on lower_) one of its own boundary ports.
    PortAssigner::PortLookup PortAssigner::findSourceFor(Hyperedge* edge) const {
        for (const auto& node : upper_.nodes)
            for (const Port& p : node_layout_.at(node.get()).source_ports)
                if (p.edge == edge) return { node.get(), p.x, true };
        return {};
    }

    PortAssigner::PortLookup PortAssigner::findTargetFor(Hyperedge* edge) const {
        for (const auto& node : lower_.nodes)
            for (const Port& p : node_layout_.at(node.get()).target_ports)
                if (p.edge == edge) return { node.get(), p.x, true };
        return {};
    }

    // ── Port ordering ─────────────────────────────────────────────────────────────
    //
    // Port ordering policy (crossing minimisation):
    //
    // Hyperedges are ranked by descending y-coordinate, so a lower hyperedge_order
    // index means the hyperedge sits higher on the canvas.
    //
    // For a generating node u, pos(u, e) encodes where u sits within the horizontal
    // span of hyperedge e:
    //   pos = 0  ->  u is the leftmost  node of e  (min X among sources ∪ targets)
    //   pos = 2  ->  u is the rightmost node of e  (max X among sources ∪ targets)
    //   pos = 1  ->  u is in between
    //
    //  When pos(u, e1) != pos(u, e2):
    //   A node that is the rightmost of its hyperedge receives the leftmost port
    //   on the generating node, and vice-versa. This minimises crossings. So, the
    //   ordering of ports will be performed by descending pos(u, e) value.
    //
    // Tie-breaking when pos(u, e1) == pos(u, e2):
    //
    //   pos = 2 (both edges reach their rightmost node here — ports cluster left):
    //     Source ports: higher hyperedge (lower index) goes first (leftmost port).
    //     Target ports: lower  hyperedge (higher index) goes first.
    //
    //   pos = 1 (middle nodes, order has little impact):
    //     Same rule as pos = 2.
    //
    //   pos = 0 (both edges reach their leftmost node here — ports cluster right):
    //     Source ports: higher hyperedge (lower index) goes last  (rightmost port).
    //     Target ports: lower  hyperedge (higher index) goes last.
    //
    // This is actually the port ordering policy described in the paper.

    void PortAssigner::orderPorts(Node* node, std::vector<Port>& ports, bool source) const {
        if (ports.empty()) return;
        std::sort(ports.begin(), ports.end(),
            [this, node, source](const Port& a, const Port& b) {
                int pos_a = nodePositionInEdge(a.edge, node);
                int pos_b = nodePositionInEdge(b.edge, node);
                if (pos_a != pos_b) return pos_a > pos_b;

                size_t size_a = 0;
                size_t size_b = 0;
                switch (pos_a) {
                case 2:
                    // If they both draw in position, it might be the case that one of the
                    // edges has two nodes as rightmost and the other has only one, so we
                    // break the tie giving priority to the one with fewer rightmost nodes,
                    // which is more likely to cause crossings if placed in the middle.
                    size_a = rightmost_nodes_.at(a.edge).size();
                    size_b = rightmost_nodes_.at(b.edge).size();
                    if (size_a != size_b) {
                        return size_a < size_b;
                    }
                    // If they have the same number, the tie is broken by the hyperedge order, as
                    // executed bellow for pos = 1.
                case 1:
                    return source ? hyperedge_order_.at(a.edge) < hyperedge_order_.at(b.edge)
                        : hyperedge_order_.at(a.edge) > hyperedge_order_.at(b.edge);
                case 0:
                    // The same works for leftmost nodes, but in reverse: the one with fewer leftmost
                    // nodes is more likely to cause crossings if placed in the middle.
                    size_a = leftmost_nodes_.at(a.edge).size();
                    size_b = leftmost_nodes_.at(b.edge).size();
                    if (size_a != size_b) {
                        return size_a > size_b;
                    }
                    return source ? hyperedge_order_.at(a.edge) > hyperedge_order_.at(b.edge)
                        : hyperedge_order_.at(a.edge) < hyperedge_order_.at(b.edge);
                default: return false;
                }
            });
    }


    // ── Port spacing ──────────────────────────────────────────────────────────────
    //
    // Ports are distributed evenly across the node's horizontal span.
    // With n ports, spacing = node_width / (n + 1), so the i-th port sits at
    //   min_x + spacing * (i + 1) and no port ever coincides with a node boundary.
    // Returns MIN_VERTICAL_SEP when there are no ports or the spacing of the node.

    double PortAssigner::arrangeSymmetrically(Node* node, std::vector<Port>& ports) const {
        int n = static_cast<int>(ports.size());
        if (n == 0) return MIN_VERTICAL_SEP;
        double node_width = node->getWidth();
        double node_x = node_layout_.at(node).x;
        double spacing = node_width / (n + 1);
        double min_x = node_x - node_width / 2.0;
        for (int i = 0; i < n; ++i)
            ports[i].x = min_x + spacing * (i + 1);
        if (node->isDummy()) return MIN_VERTICAL_SEP;
        return spacing;
    }

    double PortAssigner::redistributePorts(std::vector<Port>& ports,
        const std::unordered_set<Port*>& fixed,
        double node_x, double node_width) const
    {
        if (static_cast<int>(ports.size()) <= 1) return MIN_VERTICAL_SEP;

        double left_boundary = node_x - node_width / 2.0;
        double right_boundary = node_x + node_width / 2.0;
        double min_spacing = MIN_VERTICAL_SEP;

        // Collect the x coordinate of the anchors: fixed ports and node boundaries.
        // The spacing between the gaps defined by these anchors will be used to 
        // redistribute the free ports evenly.
        std::vector<double> anchors;
        anchors.push_back(left_boundary);
        for (Port& p : ports)
            if (fixed.count(&p)) anchors.push_back(p.x);
        anchors.push_back(right_boundary);

        int anchor_idx = 0;
        std::vector<Port*> current_gap;

        auto populateGap = [&]() {
            if (current_gap.empty()) return;
            double lo = anchors[anchor_idx];
            double hi = anchors[anchor_idx + 1];
            int    k = static_cast<int>(current_gap.size());
            double spacing = (hi - lo) / (k + 1);
            min_spacing = std::min(min_spacing, spacing);
            for (int idx = 0; idx < k; ++idx)
                current_gap[idx]->x = lo + spacing * (idx + 1);
            current_gap.clear();
            };

        // Ports are already sorted by ascending x coordinate, so we can just loop over
        // them and collect the free ports in the current gap until we hit a fixed port,
        // at which point we populate the gap.
        for (Port& p : ports) {
            if (fixed.count(&p)) {
                populateGap();
                ++anchor_idx;
            }
            else {
                current_gap.push_back(&p);
            }
        }
        populateGap(); // handle any trailing free ports after the last fixed anchor
        return min_spacing;
    }


    // ── buildPorts ────────────────────────────────────────────────────────────────
    //
    // Main entry point for port assignment on a single layer pair.
    // Steps:
    //   1. Register a placeholder port (x = 0) on every incident node.
    //   2. Order ports according to the crossing-minimisation policy.
    //   3. Assign actual x coordinates evenly across each node's span.
    //
    // Returns the minimum port spacing produced across all nodes in the pair,
    // which determines the minimum spacing required between the upper and lower 
    // layers to consider vertical overlapping conflicts.

    double PortAssigner::buildPorts() {
        for (const auto& edge : upper_.outgoing_edges) {
            for (const auto& src : edge->getSources())
                node_layout_[src.get()].source_ports.push_back({ edge.get(), 0.0 });
            for (const auto& tgt : edge->getTargets())
                node_layout_[tgt.get()].target_ports.push_back({ edge.get(), 0.0 });
        }

        for (const auto& node : upper_.nodes)
            orderPorts(node.get(), node_layout_[node.get()].source_ports, true);
        for (const auto& node : lower_.nodes)
            orderPorts(node.get(), node_layout_[node.get()].target_ports, false);

        double min_spacing = MIN_VERTICAL_SEP;
        for (const auto& node : upper_.nodes)
            min_spacing = std::min(min_spacing, arrangeSymmetrically(node.get(), node_layout_[node.get()].source_ports));
        for (const auto& node : lower_.nodes)
            min_spacing = std::min(min_spacing, arrangeSymmetrically(node.get(), node_layout_[node.get()].target_ports));

        return min_spacing;
    }

} // namespace port_assignment_internal

// ============================================================================
// PortAssigner::reduceHorizontalJogs: lines up a source and a target port of
// one hyperedge that are nearly on one vertical line (or share the edge's
// leftmost or rightmost node), a fan's mirrored lines only together.
// ============================================================================

namespace port_assignment_internal {

    using namespace hypergraph_logic;

    // True iff moving this node's port toward 'other_x' would have to leapfrog
    // its own same-node neighbour in that direction -- i.e. that neighbour is
    // already sitting between us and where we'd be aligning to.
    static bool wouldCrossNeighbour(Node* node, const std::vector<Port>& ports, int idx,
        double node_x, double other_x, bool moving_right)
    {
        if (node->isDummy()) return false; // a dummy has only one port; nothing to cross
        if (moving_right) {
            double next_port = (idx == static_cast<int>(ports.size()) - 1) ? node_x + node->getWidth() / 2.0 : ports[idx + 1].x;
            return next_port <= other_x;
        }
        double prev_port = (idx == 0) ? node_x - node->getWidth() / 2.0 : ports[idx - 1].x;
        return prev_port >= other_x;
    }

    // ── Reduce horizontal jogs ──────────────────────────────────────────────────────────────
    //
    // A source port and a target port of the same hyperedge that are nearly on one vertical line,
    // or that belong to a source and a target sharing the edge's leftmost or rightmost position,
    // are aligned when that is possible without crossing or crowding their neighbour ports: this
    // removes an unnecessary horizontal jog and gives the hypergraph a cleaner look. Candidates
    // from every edge of the layer pair are aligned closest first (see below).
    double PortAssigner::reduceHorizontalJogs() const {
        double min_spacing = MIN_VERTICAL_SEP;

        // A root whose only connection is this one port (as source), or a leaf whose
        // only connection is this one port (as target), can take its whole box along
        // to align it: the range returned is where its centre, and so its port, may
        // go without coming closer than the block separation to its neighbours.
        auto movableBox = [&](Node* node, bool as_source) -> std::optional<std::pair<double, double>> {
            if (node->isDummy()) return std::nullopt;
            const NodeLayout& nl = node_layout_.at(node);
            const auto& own = as_source ? nl.source_ports : nl.target_ports;
            const auto& other = as_source ? nl.target_ports : nl.source_ports;
            if (own.size() != 1 || !other.empty()) return std::nullopt;

            const auto& nodes = as_source ? upper_.nodes : lower_.nodes;
            const int i = positionInLayer(node, as_source);
            const int k = static_cast<int>(nodes.size());
            double low = -std::numeric_limits<double>::infinity();
            double high = std::numeric_limits<double>::infinity();
            if (i > 0) {
                Node* l = nodes[i - 1].get();
                low = node_layout_.at(l).x + (l->getWidth() + node->getWidth()) * 0.5 + block_sep_;
            }
            if (i < k - 1) {
                Node* r = nodes[i + 1].get();
                high = node_layout_.at(r).x - (node->getWidth() + r->getWidth()) * 0.5 - block_sep_;
            }
            if (low > high) return std::nullopt;
            return std::pair<double, double>{ low, high };
            };

        auto moveBox = [&](Node* node, Port& port, double x) {
            node_layout_.at(node).x = x;
            port.x = x;
            };

        // The following lambda tries to align one specific source port and one specific
        // target port of the same edge by moving both to the midpoint of the intersection of
        // their corresponding spans. The span of a port is the horizontal interval where it
        // can be moved without creating a conflict with its neighbour ports.
        // If one of the nodes can take its box along (see movableBox), only that one moves,
        // under or over the other's port; if both can, they meet at the point of their
        // common range closest to the middle of their ports.
        auto alignPort = [&](Node* src_node, Node* tgt_node,
            std::vector<Port>& src_ports, int si,
            std::vector<Port>& tgt_ports, int ti) -> bool {
                double src_x = node_layout_.at(src_node).x;
                double tgt_x = node_layout_.at(tgt_node).x;

                if (src_node->isDummy() && tgt_node->isDummy()) return false;
                if (src_ports[si].x == tgt_ports[ti].x) return true; // Already aligned

                const std::optional<std::pair<double, double>> src_box = movableBox(src_node, true);
                const std::optional<std::pair<double, double>> tgt_box = movableBox(tgt_node, false);
                const double a = src_ports[si].x, b = tgt_ports[ti].x;
                if (src_box && tgt_box) {
                    const double lo = std::max(src_box->first, tgt_box->first);
                    const double hi = std::min(src_box->second, tgt_box->second);
                    if (lo <= hi) {
                        const double x = std::clamp((a + b) * 0.5, lo, hi);
                        moveBox(src_node, src_ports[si], x);
                        moveBox(tgt_node, tgt_ports[ti], x);
                        return true;
                    }
                }
                else if (src_box && src_box->first <= b && b <= src_box->second) {
                    moveBox(src_node, src_ports[si], b);
                    return true;
                }
                else if (tgt_box && tgt_box->first <= a && a <= tgt_box->second) {
                    moveBox(tgt_node, tgt_ports[ti], a);
                    return true;
                }

                // Let's see if there is any port in between the two. If there is
                // we don't align them but if there isn't we will align them.
                bool src_moving_right = src_ports[si].x < tgt_ports[ti].x;
                if (wouldCrossNeighbour(src_node, src_ports, si, src_x, tgt_ports[ti].x, src_moving_right)) return false;
                if (wouldCrossNeighbour(tgt_node, tgt_ports, ti, tgt_x, src_ports[si].x, !src_moving_right)) return false;

                std::pair<double, double> src_span, tgt_span;

                if (src_node->isDummy()) {
                    src_span = { src_ports[si].x, src_ports[si].x };
                }
                else {
                    src_span.first = (si == 0)
                        ? src_x - src_node->getWidth() / 2.0 : src_ports[si - 1].x;
                    src_span.second = (si == static_cast<int>(src_ports.size()) - 1)
                        ? src_x + src_node->getWidth() / 2.0 : src_ports[si + 1].x;
                }

                if (tgt_node->isDummy()) {
                    tgt_span = { tgt_ports[ti].x, tgt_ports[ti].x };
                }
                else {
                    tgt_span.first = (ti == 0)
                        ? tgt_x - tgt_node->getWidth() / 2.0 : tgt_ports[ti - 1].x;
                    tgt_span.second = (ti == static_cast<int>(tgt_ports.size()) - 1)
                        ? tgt_x + tgt_node->getWidth() / 2.0 : tgt_ports[ti + 1].x;
                }

                double inter_lo = std::max(src_span.first, tgt_span.first);
                double inter_hi = std::min(src_span.second, tgt_span.second);
                if (inter_lo > inter_hi) return false;

                double new_x = (inter_lo + inter_hi) / 2.0;
                src_ports[si].x = new_x;
                tgt_ports[ti].x = new_x;

                return true;
            };

        auto findPortIndex = [](const std::vector<Port>& ports, const Hyperedge* edge) {
            return static_cast<int>(std::find_if(ports.begin(), ports.end(),
                [edge](const Port& p) { return p.edge == edge; }) - ports.begin());
            };

        // ── Step 1: collect the candidate pairs of every edge ──────────────────
        //
        // A candidate is one source port and one target port of the same edge
        // that we would like to see on one vertical line. Two kinds:
        //
        //  a) Nearly vertical ports: closer than the block separation / 2. Two nodes of
        //     a layer are at least the block separation apart (plus half their widths)
        //     and ports lie inside their node, so two ports of one edge in the
        //     same layer are more than the block separation apart: a port has at most
        //     one partner this close, and one sweep over both sides sorted by x
        //     finds every such pair.
        //
        //  b) Shared extremes: a source and a target that are both the edge's
        //     leftmost (or both its rightmost) node, i.e. at the same x. Their
        //     ports may be further apart than (a) allows -- orderPorts pushes
        //     them towards the node's side and the two nodes may differ in width
        //     or port count -- but aligning them still straightens the edge's end.
        //
        // alignPort decides whether a candidate can actually be aligned.
        struct Candidate {
            Hyperedge* edge;
            Node* src_node;
            Node* tgt_node;
            double distance; // |source port x - target port x| before aligning
        };
        std::vector<Candidate> candidates;

        auto portX = [&](Node* node, Hyperedge* e, bool source) {
            const auto& ports = source ? node_layout_.at(node).source_ports : node_layout_.at(node).target_ports;
            return ports[findPortIndex(ports, e)].x;
            };

        for (const auto& edge : upper_.outgoing_edges) {
            Hyperedge* e = edge.get();
            const size_t first = candidates.size();
            auto addCandidate = [&](Node* src_node, Node* tgt_node) {
                for (size_t k = first; k < candidates.size(); ++k)
                    if (candidates[k].src_node == src_node && candidates[k].tgt_node == tgt_node) return;
                candidates.push_back({ e, src_node, tgt_node,
                    std::abs(portX(src_node, e, true) - portX(tgt_node, e, false)) });
                };

            // a) Sweep the edge's source and target ports in ascending x.
            std::vector<std::pair<double, Node*>> src_side, tgt_side;
            for (const auto& s : edge->getSources()) src_side.push_back({ portX(s.get(), e, true), s.get() });
            for (const auto& t : edge->getTargets()) tgt_side.push_back({ portX(t.get(), e, false), t.get() });
            std::sort(src_side.begin(), src_side.end());
            std::sort(tgt_side.begin(), tgt_side.end());
            size_t i = 0, j = 0;
            while (i < src_side.size() && j < tgt_side.size()) {
                const double sx = src_side[i].first, tx = tgt_side[j].first;
                if (std::abs(sx - tx) < block_sep_ * 0.5) {
                    addCandidate(src_side[i].second, tgt_side[j].second);
                    ++i; ++j; // each has no other partner this close
                }
                else if (sx < tx) ++i;
                else              ++j;
            }

            // b) Shared leftmost / rightmost node: one source and one target at the
            //    same x (two nodes of one layer never share it).
            for (const auto* extremes : { &leftmost_nodes_.at(e), &rightmost_nodes_.at(e) }) {
                if (extremes->size() != 2) continue;
                const bool front_is_src = edge->containsSource(extremes->front()->shared_from_this());
                addCandidate(front_is_src ? extremes->front() : extremes->back(),
                             front_is_src ? extremes->back() : extremes->front());
            }
        }

        // ── Step 2: align them, closest first ──────────────────────────────────
        //
        // Aligning a port narrows the room of its neighbours on the same node,
        // so the order matters when candidates compete for a node. The nearly
        // aligned pairs go first: theirs are the most visible jogs and the
        // cheapest to remove. Ties keep the edges' order in the layer. A port
        // is aligned at most once: a later candidate that would pull an already
        // aligned port elsewhere is skipped.
        std::stable_sort(candidates.begin(), candidates.end(),
            [](const Candidate& a, const Candidate& b) { return a.distance < b.distance; });

        // We keep track of the adjusted ports to arrange the others symmetrically at the end.
        std::unordered_map<Node*, std::unordered_set<Port*>> adjusted_src;
        std::unordered_map<Node*, std::unordered_set<Port*>> adjusted_tgt;
        std::unordered_set<Port*> aligned;
        // The line of a fan mirroring the candidate's (see findFan), if the
        // candidate is a line of a fan and not its middle one: its source
        // node, its target node and its hyperedge.
        struct Mirror { Node* src = nullptr; Node* tgt = nullptr; Hyperedge* edge = nullptr; };
        auto mirrorOf = [&](const Candidate& c) {
            Mirror m;
            std::vector<FanLine> fan;
            for (const bool bottom : { true, false }) {
                Node* box = bottom ? c.src_node : c.tgt_node;
                if (!findFan(box, bottom, bottom ? upper_ : lower_, bottom ? lower_ : upper_, node_layout_, block_sep_, fan)) continue;
                const int k = static_cast<int>(fan.size());
                for (int i = 0; i < k; ++i) {
                    if (fan[i].own->edge != c.edge) continue;
                    const int j = k - 1 - i;
                    if (j == i) return m; // the middle line of an odd fan: free
                    if (fanPairFree(fan[i], fan[j])) return m; // a held partner: free too
                    m.edge = fan[j].own->edge;
                    m.src = bottom ? box : fan[j].partner;
                    m.tgt = bottom ? fan[j].partner : box;
                    return m;
                }
            }
            return m;
            };

        // Aligns one pair; true when it is aligned afterwards.
        auto alignPair = [&](Node* src_node, Node* tgt_node, Hyperedge* edge) {
            auto& src_ports = node_layout_.at(src_node).source_ports;
            auto& tgt_ports = node_layout_.at(tgt_node).target_ports;
            const int si = findPortIndex(src_ports, edge);
            const int ti = findPortIndex(tgt_ports, edge);
            if (src_ports[si].x == tgt_ports[ti].x) return true;
            if (aligned.count(&src_ports[si]) || aligned.count(&tgt_ports[ti])) return false;
            return alignPort(src_node, tgt_node, src_ports, si, tgt_ports, ti);
            };
        auto record = [&](Node* src_node, Node* tgt_node, Hyperedge* edge) {
            auto& src_ports = node_layout_.at(src_node).source_ports;
            auto& tgt_ports = node_layout_.at(tgt_node).target_ports;
            const int si = findPortIndex(src_ports, edge);
            const int ti = findPortIndex(tgt_ports, edge);
            aligned.insert(&src_ports[si]);
            aligned.insert(&tgt_ports[ti]);
            adjusted_src[src_node].insert(&src_ports[si]);
            adjusted_tgt[tgt_node].insert(&tgt_ports[ti]);
            };

        for (const Candidate& c : candidates) {
            auto& src_ports = node_layout_.at(c.src_node).source_ports;
            auto& tgt_ports = node_layout_.at(c.tgt_node).target_ports;
            const int si = findPortIndex(src_ports, c.edge);
            const int ti = findPortIndex(tgt_ports, c.edge);
            if (aligned.count(&src_ports[si]) || aligned.count(&tgt_ports[ti])) continue;

            // A line of a fan is aligned only together with its mirror line:
            // both are tried, and if either fails both are put back as they were.
            const Mirror m = mirrorOf(c);
            if (m.edge) {
                std::vector<Node*> touched{ c.src_node, c.tgt_node, m.src, m.tgt };
                std::sort(touched.begin(), touched.end());
                touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
                std::vector<NodeLayout> saved;
                for (Node* n : touched) saved.push_back(node_layout_.at(n));

                if (alignPair(c.src_node, c.tgt_node, c.edge) && alignPair(m.src, m.tgt, m.edge)) {
                    record(c.src_node, c.tgt_node, c.edge);
                    record(m.src, m.tgt, m.edge);
                }
                else {
                    // Same-size vectors are assigned in place, so every Port*
                    // kept elsewhere still points to the same port.
                    for (size_t n = 0; n < touched.size(); ++n) node_layout_.at(touched[n]) = saved[n];
                }
                continue;
            }

            if (alignPort(c.src_node, c.tgt_node, src_ports, si, tgt_ports, ti))
                record(c.src_node, c.tgt_node, c.edge);
        }

        // Redistribute symetrically the free ports.
        for (auto& [node, fixed] : adjusted_src)
            min_spacing = std::min(min_spacing,
                redistributePorts(node_layout_.at(node).source_ports, fixed,
                    node_layout_.at(node).x, node->getWidth()));
        for (auto& [node, fixed] : adjusted_tgt)
            min_spacing = std::min(min_spacing,
                redistributePorts(node_layout_.at(node).target_ports, fixed,
                    node_layout_.at(node).x, node->getWidth()));

        return min_spacing;
    }

} // namespace port_assignment_internal

// ============================================================================
// PortAssigner::solveVerticalOverlaps: finds vertical segments of one gap that
// come too close (detectConflicts, solveConflict) and spreads their ports
// apart (rearrangeConflictingPorts, then the re-spread of each box side).
// ============================================================================

namespace port_assignment_internal {

    using namespace hypergraph_logic;

    // ── Conflict detection ────────────────────────────────────────────────────────
    //
    // Flags every upper/lower node pair whose port spans (the source ports of the
    // upper node, the target ports of the lower one) come closer than
    // min_vertical_sep. This is a necessary (but not sufficient) condition for a
    // vertical-segment overlap. The actual check happens in solveConflict.
    //
    // Every port lies on its node's box and the boxes of a layer are at least
    // the block separation apart, which is never under 2 * MIN_VERTICAL_SEP
    // (LayoutSettings), so the spans of each layer are disjoint and sorted, even
    // after widening the upper ones by min_vertical_sep on each side. Two pointers
    // then find every pair of intersecting spans: whichever span ends first cannot
    // reach any later span of the other layer, so that pointer advances.
    //
    // Sweeping by the span's end, not by the node's x, matters when boxes differ
    // in width: a wide box may reach past its neighbour in the other layer and
    // conflict with the node after it.

    std::vector<std::pair<Node*, Node*>>
        PortAssigner::detectConflicts(double min_vertical_sep) const {
        struct Span { Node* node; double lo, hi; };
        auto spans = [&](const LayerData& layer, bool upper) {
            std::vector<Span> result;
            for (const auto& n : layer.nodes) {
                const NodeLayout& nl = node_layout_.at(n.get());
                const std::vector<Port>& ports = upper ? nl.source_ports : nl.target_ports;
                if (!ports.empty()) result.push_back({ n.get(), ports.front().x, ports.back().x });
            }
            return result;
        };
        const std::vector<Span> upper = spans(upper_, true);
        const std::vector<Span> lower = spans(lower_, false);

        std::vector<std::pair<Node*, Node*>> conflicts;
        size_t i = 0, j = 0;
        while (i < upper.size() && j < lower.size()) {
            const Span& xi = upper[i];
            const Span& yj = lower[j];
            if (yj.lo - xi.hi < min_vertical_sep && xi.lo - yj.hi < min_vertical_sep)
                conflicts.emplace_back(xi.node, yj.node);

            if (xi.hi + min_vertical_sep < yj.hi) i++;
            else j++;
        }
        return conflicts;
    }


    // ── shiftWithFixedPort ────────────────────────────────────────────────────────
    //
    // Shifts 'moving_port' left (left=true) or right (left=false) relative to
    // 'fixed_x' using the barycentric ratio:
    //
    //   new_x = fixed_x - min(gap_to_left_neighbour / 3, min_sep)   [left case]
    //   new_x = fixed_x + min(gap_to_right_neighbour / 3, min_sep)  [right case]
    //
    // The neighbour is the adjacent port in the direction of movement, or the node
    // boundary when moving_port is the outermost port on that side.
    //
    // When the node has only one port there is no neighbour, so the port is placed
    // at the midpoint between fixed_x and the corresponding node boundary. We move
    // the barycentric or mid point depending on the number of brother ports to avoid
    // having very unbalanced spacings between the many ports.
    //
    // NOTE: This function is only called when the moving node is a real node.

    void PortAssigner::shiftWithFixedPort(double fixed_x, Node* moving_node,
        Port& moving_port, int port_index,
        const std::vector<Port>& ports,
        double min_sep, bool left) const
    {
        double node_x = node_layout_.at(moving_node).x;

        if (left) {
            double neighbour_x = (port_index == 0)
                ? node_x - moving_node->getWidth() / 2.0
                : ports[port_index - 1].x;
            moving_port.x = (ports.size() == 1)
                ? (neighbour_x + fixed_x) / 2.0
                : fixed_x - std::min((fixed_x - neighbour_x) / 3.0, min_sep);
        }
        else {
            double neighbour_x = (port_index == static_cast<int>(ports.size()) - 1)
                ? node_x + moving_node->getWidth() / 2.0
                : ports[port_index + 1].x;
            moving_port.x = (ports.size() == 1)
                ? (fixed_x + neighbour_x) / 2.0
                : fixed_x + std::min((neighbour_x - fixed_x) / 3.0, min_sep);
        }
    }


    // ── Edge-topology helpers ─────────────────────────────────────────────────────

    static bool isLeftmost(Node* node, Hyperedge* edge,
        const std::unordered_map<Hyperedge*, std::vector<Node*>>& leftmost_nodes)
    {
        const auto& v = leftmost_nodes.at(edge);
        return std::find(v.begin(), v.end(), node) != v.end();
    }

    static bool isRightmost(Node* node, Hyperedge* edge,
        const std::unordered_map<Hyperedge*, std::vector<Node*>>& rightmost_nodes)
    {
        const auto& v = rightmost_nodes.at(edge);
        return std::find(v.begin(), v.end(), node) != v.end();
    }


    // ── rearrangeConflictingPorts ─────────────────────────────────────────────────
    //
    // Given the contiguous ranges of conflicting ports in the upper and lower port
    // lists, redistributes them to eliminate the overlap. We avoid moving dummy ports
    // to avoid having horizontal jogs in the dummy chains, which would not be very 
    // aesthetic. Three cases (a fourth, both dummy, is handled elsewhere -- see
    // below):
    //
    //   Upper dummy -> upper port is fixed. Move the one or two conflicting
    //                  lower ports using shiftWithFixedPort.
    //
    //   Lower dummy -> symmetric: lower port is fixed, move upper port(s).
    //
    //   Neither dummy -> merge all conflicting ports from both nodes into a
    //                    single sorted list using edge-topology tie-breaking,
    //                    then redistribute them evenly over a computed interval.

    void PortAssigner::rearrangeConflictingPorts(
        Node* upper_node, Node* lower_node,
        std::vector<Port>& upper_ports, std::vector<Port>& lower_ports,
        std::pair<int, int> upper_range, std::pair<int, int> lower_range,
        double min_sep)
    {
        // ── Both dummy ────────────────────────────────────────────────────────────
        // Dummy-to-dummy conflicts are fully resolved by straightenDummyChains(), 
        // which runs before this pass and moves entire chains as rigid units.
        if (upper_node->isDummy() && lower_node->isDummy()) return;

        // ── Upper dummy: keep upper port fixed, move lower port(s) ───────────────
        // The dummy part can only have one port, so upper_range is useless.
        if (upper_node->isDummy()) {
            double fixed_x = upper_ports[0].x;
            if (lower_range.first == lower_range.second) {
                int idy = lower_range.first;
                Port& lp = lower_ports[idy];
                if (fixed_x < lp.x) shiftWithFixedPort(fixed_x, lower_node, lp, idy, lower_ports, min_sep, false);
                else if (fixed_x > lp.x) shiftWithFixedPort(fixed_x, lower_node, lp, idy, lower_ports, min_sep, true);
                else {
                    // Use edge topology to pick direction when exactly coincident.
                    Hyperedge* le = lp.edge;
                    bool go_left = true;
                    if (isLeftmost(lower_node, le, leftmost_nodes_)) go_left = false;
                    else if (!isRightmost(lower_node, le, rightmost_nodes_)) {
                        Hyperedge* ue = upper_ports[0].edge;
                        go_left = isRightmost(upper_node, ue, rightmost_nodes_);
                    }
                    shiftWithFixedPort(fixed_x, lower_node, lp, idy, lower_ports, min_sep, go_left);
                }
            }
            else {
                // Upper port is strictly between two conflicting lower ports.
                shiftWithFixedPort(fixed_x, lower_node, lower_ports[lower_range.first], lower_range.first, lower_ports, min_sep, true);
                shiftWithFixedPort(fixed_x, lower_node, lower_ports[lower_range.second], lower_range.second, lower_ports, min_sep, false);
            }
            return;
        }

        // ── Lower dummy: symmetric — keep lower port fixed, move upper port(s) ───
        // The dummy part can only have one port, so lower_range is useless.
        if (lower_node->isDummy()) {
            double fixed_x = lower_ports[0].x;
            if (upper_range.first == upper_range.second) {
                int idx = upper_range.first;
                Port& up = upper_ports[idx];
                if (fixed_x < up.x) shiftWithFixedPort(fixed_x, upper_node, up, idx, upper_ports, min_sep, false);
                else if (fixed_x > up.x) shiftWithFixedPort(fixed_x, upper_node, up, idx, upper_ports, min_sep, true);
                else {
                    Hyperedge* le = lower_ports[0].edge;
                    bool go_left = true;
                    if (isLeftmost(lower_node, le, leftmost_nodes_)) go_left = false;
                    else if (!isRightmost(lower_node, le, rightmost_nodes_)) {
                        Hyperedge* ue = up.edge;
                        go_left = isRightmost(upper_node, ue, rightmost_nodes_);
                    }
                    shiftWithFixedPort(fixed_x, upper_node, up, idx, upper_ports, min_sep, go_left);
                }

            }
            else {
                shiftWithFixedPort(fixed_x, upper_node, upper_ports[upper_range.first], upper_range.first, upper_ports, min_sep, true);
                shiftWithFixedPort(fixed_x, upper_node, upper_ports[upper_range.second], upper_range.second, upper_ports, min_sep, false);
            }
            return;
        }

        // ── Neither dummy: merge and redistribute ─────────────────────────────────
        //
        // We merge the conflicting port sub-ranges from both nodes into a single
        // list sorted by x. Ties are broken using edge topology so that the
        // relative order that minimises crossings is preserved.
        // The merged list is then redistributed evenly over the interval
        // [leftBound, rightBound], where each bound is placed 1/3 of the way
        // into the gap between the outermost conflicting port and its neighbour
        // (or the node boundary if there is no neighbour).
        std::vector<std::pair<Port*, bool>> merged; // The boolean determines whether the port is upper (true) or lower (false).

        int i = upper_range.first, j = lower_range.first;
        while (i <= upper_range.second || j <= lower_range.second) {
            bool exhausted_upper = (i > upper_range.second);
            bool exhausted_lower = (j > lower_range.second);

            if (exhausted_upper && exhausted_lower) break; // Both ranges exhausted, we finish.
            else  if (!exhausted_upper && (exhausted_lower || upper_ports[i].x < lower_ports[j].x)) {
                merged.push_back({ &upper_ports[i++], true });
            }
            else if (!exhausted_lower && (exhausted_upper || lower_ports[j].x < upper_ports[i].x)) {
                merged.push_back({ &lower_ports[j++], false });
            }
            else {
                // Tied x: resolve by edge topology.
                Hyperedge* le = lower_ports[j].edge;
                if (isLeftmost(lower_node, le, leftmost_nodes_)) {
                    merged.push_back({ &upper_ports[i++], true });
                    merged.push_back({ &lower_ports[j++], false });
                }
                else if (isRightmost(lower_node, le, rightmost_nodes_)) {
                    merged.push_back({ &lower_ports[j++], false });
                    merged.push_back({ &upper_ports[i++], true });
                }
                else {
                    Hyperedge* ue = upper_ports[i].edge;
                    if (isLeftmost(upper_node, ue, leftmost_nodes_)) {
                        merged.push_back({ &lower_ports[j++], false });
                        merged.push_back({ &upper_ports[i++], true });
                    }
                    else {
                        merged.push_back({ &upper_ports[i++], true });
                        merged.push_back({ &lower_ports[j++], false });
                    }
                }
            }
        }
        double min_x = leftBound(upper_node, lower_node, upper_ports[upper_range.first], lower_ports[lower_range.first],
            upper_ports, lower_ports, upper_range.first, lower_range.first, min_sep, merged);

        double max_x = rightBound(upper_node, lower_node, upper_ports[upper_range.second], lower_ports[lower_range.second],
            upper_ports, lower_ports, upper_range.second, lower_range.second, min_sep, merged);

        int count = static_cast<int>(merged.size());
        if (count == 1) {
            merged[0].first->x = (min_x + max_x) / 2.0;
        }
        else if (count > 1) {
            double spacing = (max_x - min_x) / static_cast<double>((count - 1));
            for (int k = 0; k < count; ++k)
                merged[k].first->x = min_x + k * spacing;
        }

        // ── Re-spread the rest of each box's ports ────────────────────────────
        //
        // Only the conflicting range was moved, so the box's other ports may
        // now stand much closer on one side than on the other. They are spread
        // evenly again between the fixed ones: the ports just moved, and any
        // port already aligned with one across the gap. The new spacing is kept
        // only if it brings no more conflicts (two ports of the gap closer than
        // min_sep whose hyperedges' order would make their segments overlap)
        // than the box had before it; otherwise its ports go back.
        auto alignedAcross = [&](const Port& p, bool upper) {
            for (const auto& n : (upper ? lower_ : upper_).nodes)
                for (const Port& q : upper ? node_layout_.at(n.get()).target_ports : node_layout_.at(n.get()).source_ports)
                    if (q.edge == p.edge && std::abs(q.x - p.x) < 1e-6) return true;
            return false;
        };
        auto conflictsOf = [&](const std::vector<Port>& ports, bool upper) {
            int c = 0;
            for (const auto& n : (upper ? lower_ : upper_).nodes)
                for (const Port& q : upper ? node_layout_.at(n.get()).target_ports : node_layout_.at(n.get()).source_ports)
                    for (const Port& p : ports) {
                        if (std::abs(p.x - q.x) >= min_sep) continue;
                        const int up = hyperedge_order_.at(upper ? p.edge : q.edge);
                        const int low = hyperedge_order_.at(upper ? q.edge : p.edge);
                        if (up > low) ++c;
                    }
            return c;
        };
        // Each run of free ports (between two fixed ones, or a fixed one and
        // the box's edge) is re-spread on its own. Its room is the stretch
        // between those two anchors minus a forbidden zone of min_sep around
        // every port across the gap that one of the run's ports would conflict
        // with; the run's ports are spread evenly over what is left, measured
        // along the allowed pieces only, so their order is kept and they step
        // over the forbidden zones. With nothing forbidden that is the plain
        // even spacing of redistributePorts. A run is kept only if it brings
        // no new conflict, so one that would can stay as it was without
        // holding back the others.
        auto wouldConflict = [&](const Port& p, const Port& q, bool upper) {
            const int up = hyperedge_order_.at(upper ? p.edge : q.edge);
            const int low = hyperedge_order_.at(upper ? q.edge : p.edge);
            return up > low;
        };
        // Spreads ports start..end of a side evenly between their anchors (the
        // ports just outside the run, or the box's edges); then a port that
        // falls within min_sep of a port across it would conflict with (its
        // own zones only) moves to the nearer edge of that zone, or the other
        // edge if the nearer would pass a neighbour.
        auto spreadRun = [&](Node* node, std::vector<Port>& ports, int start, int end, bool upper) {
            const int k = static_cast<int>(ports.size());
            const double half = node->getWidth() * 0.5, x = node_layout_.at(node).x;
            const double lo = start > 0 ? ports[start - 1].x : x - half;
            const double hi = end + 1 < k ? ports[end + 1].x : x + half;
            if (hi <= lo) return;

            const int count = end - start + 1;
            const double step = (hi - lo) / (count + 1);
            std::vector<double> xs(count);
            for (int i = 0; i < count; ++i) xs[i] = lo + step * (i + 1);
            constexpr double kOut = 1e-6;
            for (int i = 0; i < count; ++i) {
                // This port's zones, merged.
                std::vector<std::pair<double, double>> zones;
                for (const auto& n : (upper ? lower_ : upper_).nodes)
                    for (const Port& q : upper ? node_layout_.at(n.get()).target_ports : node_layout_.at(n.get()).source_ports)
                        if (wouldConflict(ports[start + i], q, upper)) zones.push_back({ q.x - min_sep, q.x + min_sep });
                std::sort(zones.begin(), zones.end());
                std::vector<std::pair<double, double>> merged_zones;
                for (const auto& z : zones) {
                    if (!merged_zones.empty() && z.first <= merged_zones.back().second)
                        merged_zones.back().second = std::max(merged_zones.back().second, z.second);
                    else merged_zones.push_back(z);
                }
                for (const auto& [zlo, zhi] : merged_zones) {
                    if (xs[i] <= zlo || xs[i] >= zhi) continue;
                    const double left = i > 0 ? xs[i - 1] : lo, right = i + 1 < count ? xs[i + 1] : hi;
                    const double to_lo = zlo - kOut, to_hi = zhi + kOut;
                    const bool lo_ok = to_lo > left, hi_ok = to_hi < right;
                    if (lo_ok && (!hi_ok || xs[i] - zlo <= zhi - xs[i])) xs[i] = to_lo;
                    else if (hi_ok) xs[i] = to_hi;
                    break;
                }
            }
            for (int i = 0; i < count; ++i) ports[start + i].x = xs[i];
        };
        // Spreads every run of free ports ('is_fixed' false) in turn; with
        // 'each_on_its_own', a run that adds a conflict goes back on its own.
        // Returns false if the whole spread added a conflict (then undone).
        auto spreadRuns = [&](Node* node, std::vector<Port>& ports, const std::vector<char>& is_fixed, bool upper,
            bool each_on_its_own) {
            const int k = static_cast<int>(ports.size());
            const std::vector<Port> all_saved = ports;
            const int at_start = conflictsOf(ports, upper);
            int conflicts = at_start;
            for (int start = 0; start < k; ) {
                if (is_fixed[start]) { ++start; continue; }
                int end = start;
                while (end + 1 < k && !is_fixed[end + 1]) ++end;
                const std::vector<Port> saved = ports;
                spreadRun(node, ports, start, end, upper);
                if (each_on_its_own) {
                    const int now = conflictsOf(ports, upper);
                    if (now > conflicts) ports = saved; // same size: assigned in place
                    else conflicts = now;
                }
                start = end + 1;
            }
            if (!each_on_its_own && conflictsOf(ports, upper) > at_start) { ports = all_saved; return false; }
            return true;
        };
        // First the whole side, the ports just repaired included (only those
        // aligned across stay): the repair spaced them together with the other
        // box's ports, which leaves this box's own spacing uneven. If that
        // brings a conflict back, only the runs outside the repaired range.
        auto respread = [&](Node* node, std::vector<Port>& ports, std::pair<int, int> range, bool upper) {
            const int k = static_cast<int>(ports.size());
            if (node->isDummy() || k < 2) return;
            std::vector<char> is_fixed(k, 0);
            for (int p = 0; p < k; ++p) is_fixed[p] = alignedAcross(ports[p], upper);
            if (spreadRuns(node, ports, is_fixed, upper, false)) return;
            for (int p = range.first; p <= range.second; ++p) is_fixed[p] = 1;
            spreadRuns(node, ports, is_fixed, upper, true);
        };
        respread(upper_node, upper_ports, upper_range, true);
        respread(lower_node, lower_ports, lower_range, false);
    }

    // Let x_o be the leftmost conflicting upper port and y_o its analogue. In this sense,
    // let x_-1 be the previous upper port or node boundary and y_-1 the previous lower port.
    // Then,
    // - If x_-1 < y_-1, then there are two cases:
    //  1) If pos(x_o) < pos(y_o), we locate x_-1 independently at x_o - (x_o - x_-1) / 3 if no new
    //     conflict is created, otherwise set the left merge bound (min_x) at x_o - (x_o - y_-1) / 3.
    //  2) If pos(x_o) > pos(y_o), the left merge bound is located at y_o - (y_o - y_-1) / 3.
    // - If x_-1 > y_-1, there are also two cases:
    //  1) If pos(x_o) > pos(y_o), we locate y_-1 independently at y_o - (y_o - y_-1) / 3 if no new
    //      conflict is created, otherwise set the left merge bound (min_x) at y_o - (y_o - x_-1) / 3.
    //  2) If pos(x_o) < pos(y_o), the left merge bound is located at x_o - (x_o - x_-1) / 3.
    // - If x_-1 == y_-1, we set the left merge bound at min{x_o - (x_o - x_-1) / 3, y_o - (y_o - y_-1) / 3}.
    // Here, pos(x_o) and pos(y_o) are the positions in the merged list, different to pos(node, edge).

    double PortAssigner::leftBound(Node* upper_node, Node* lower_node, Port& x_o, Port& y_o,
        std::vector<Port>& upper_ports, std::vector<Port>& lower_ports,
        int idx, int idy, double min_sep, std::vector<std::pair<Port*, bool>>& merged) {
        double left_upper_bound = (idx == 0) ? node_layout_.at(upper_node).x - upper_node->getWidth() / 2.0 : upper_ports[idx - 1].x;
        double left_lower_bound = (idy == 0) ? node_layout_.at(lower_node).x - lower_node->getWidth() / 2.0 : lower_ports[idy - 1].x;
        if (left_upper_bound < left_lower_bound) { // x_-1 < y_-1
            if (merged.front().second) { // pos(x_o) < pos(y_o)
                double desired_x = x_o.x - std::min((x_o.x - left_upper_bound) / 3.0, min_sep);
                if ((idy == 0) || (std::abs(desired_x - lower_ports[idy - 1].x) >= min_sep) ||
                    (hyperedge_order_.at(x_o.edge) <= hyperedge_order_.at(lower_ports[idy - 1].edge))) {
                    x_o.x = desired_x;
                    merged.erase(merged.begin()); // We have already placed the leftmost upper port, so we remove it from the list.
                }
                else {
                    return (2.0 * x_o.x + left_lower_bound) / 3.0; // It is the case that x_o must be in between.
                }
            }
            return (2.0 * y_o.x + left_lower_bound) / 3.0;
        }
        else if (left_upper_bound > left_lower_bound) {
            if (!merged.front().second) { // pos(x_o) > pos(y_o)
                double desired_y = y_o.x - std::min((y_o.x - left_lower_bound) / 3.0, min_sep);
                if ((idx == 0) || (std::abs(desired_y - upper_ports[idx - 1].x) >= min_sep) ||
                    (hyperedge_order_.at(y_o.edge) >= hyperedge_order_.at(upper_ports[idx - 1].edge))) {
                    y_o.x = desired_y;
                    merged.erase(merged.begin()); // We have already placed the leftmost lower port, so we remove it from the list.
                }
                else {
                    return (2.0 * y_o.x + left_upper_bound) / 3.0; // It is the case that y_o must be in between.
                }
            }
            return (2.0 * x_o.x + left_upper_bound) / 3.0;
        }
        return std::min((2.0 * x_o.x + left_upper_bound) / 3.0, (2.0 * y_o.x + left_lower_bound) / 3.0);
    }

    // Similarly for the right bound, but looking at the next ports x_n+1 and y_m+1 instead of the previous ones.
    double PortAssigner::rightBound(Node* upper_node, Node* lower_node, Port& x_n, Port& y_m,
        std::vector<Port>& upper_ports, std::vector<Port>& lower_ports,
        int idx, int idy, double min_sep, std::vector<std::pair<Port*, bool>>& merged) {
        int n = static_cast<int>(upper_ports.size()) - 1;
        int m = static_cast<int>(lower_ports.size()) - 1;
        double right_upper_bound = (idx == n) ? node_layout_.at(upper_node).x + upper_node->getWidth() / 2.0 : upper_ports[idx + 1].x;
        double right_lower_bound = (idy == m) ? node_layout_.at(lower_node).x + lower_node->getWidth() / 2.0 : lower_ports[idy + 1].x;

        if (right_upper_bound < right_lower_bound) { // x_n+1 < y_m+1
            if (!merged.back().second) { // pos(x_n) < pos(y_m)
                double desired_y = y_m.x + std::min((right_lower_bound - y_m.x) / 3.0, min_sep);
                if ((idx == n) || (std::abs(desired_y - upper_ports[idx + 1].x) >= min_sep) ||
                    (hyperedge_order_.at(y_m.edge) >= hyperedge_order_.at(upper_ports[idx + 1].edge))) {
                    y_m.x = desired_y;
                    merged.pop_back(); // We have already placed the rightmost lower port, so we remove it from the list.
                }
                else {
                    return (2.0 * y_m.x + right_upper_bound) / 3.0; // It is the case that y_m is in between
                }
            }
            return (2.0 * x_n.x + right_upper_bound) / 3.0;
        }
        else if (right_upper_bound > right_lower_bound) {
            if (merged.back().second) { // pos(x_n) > pos(y_m)
                double desired_x = x_n.x + std::min((right_upper_bound - x_n.x) / 3.0, min_sep);
                if ((idy == m) || (std::abs(desired_x - lower_ports[idy + 1].x) >= min_sep) ||
                    (hyperedge_order_.at(x_n.edge) <= hyperedge_order_.at(lower_ports[idy + 1].edge))) {
                    x_n.x = desired_x;
                    merged.pop_back(); // We have already placed the rightmost upper port, so we remove it from the list.
                }
                else {
                    return (2.0 * x_n.x + right_lower_bound) / 3.0; // It is the case that x_n is in between.
                }
            }
            return (2.0 * y_m.x + right_lower_bound) / 3.0;
        }
        return std::max((2.0 * x_n.x + right_upper_bound) / 3.0, (2.0 * y_m.x + right_lower_bound) / 3.0);
    }



    // ── solveConflict ─────────────────────────────────────────────────────────────
    //
    // Identifies the precise conflicting port index ranges within one upper/lower
    // node pair and delegates to rearrangeConflictingPorts.
    //
    // A conflict between port i (upper) and port j (lower) exists when:
    //  - their x-coordinates are closer than min_sep, and
    //  - the hyperedge order implies a crossing (upper order index > lower order index).
    //
    // The sweep advances the pointer on the side with the smaller port x, to visit every 
    // relevant (i, j) pair exactly once.

    void PortAssigner::solveConflict(Node* upper_node, Node* lower_node, double min_sep) {
        std::vector<Port>& upper_ports = node_layout_[upper_node].source_ports;
        std::vector<Port>& lower_ports = node_layout_[lower_node].target_ports;

        int s = static_cast<int>(upper_ports.size());
        int r = static_cast<int>(lower_ports.size());

        int min_ui = INT_MAX, max_ui = INT_MIN;
        int min_li = INT_MAX, max_li = INT_MIN;

        int i = 0, j = 0;
        while (i < s && j < r) {
            if (std::abs(upper_ports[i].x - lower_ports[j].x) < min_sep &&
                hyperedge_order_.at(upper_ports[i].edge) > hyperedge_order_.at(lower_ports[j].edge)) {
                min_ui = std::min(min_ui, i); max_ui = std::max(max_ui, i);
                min_li = std::min(min_li, j); max_li = std::max(max_li, j);
            }

            if (upper_ports[i].x < lower_ports[j].x) i++;
            else if (upper_ports[i].x > lower_ports[j].x) j++;
            else { i++; j++; }
        }

        if (min_ui == INT_MAX) return; // No conflict found.

        rearrangeConflictingPorts(upper_node, lower_node,
            upper_ports, lower_ports,
            { min_ui, max_ui }, { min_li, max_li },
            min_sep);
    }


    // ── solveVerticalOverlaps ─────────────────────────────────────────────────────

    void PortAssigner::solveVerticalOverlaps(double min_vertical_sep) {
        if (upper_.outgoing_edges.empty()) return;
        for (auto& [upper_node, lower_node] : detectConflicts(min_vertical_sep))
            solveConflict(upper_node, lower_node, min_vertical_sep);
    }

} // namespace port_assignment_internal
