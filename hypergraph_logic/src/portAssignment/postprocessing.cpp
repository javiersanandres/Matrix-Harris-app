// ============================================================================
// postprocessing.cpp
//
// The passes over the finished drawing: every box under the middle of its
// ports (recentreNodesUnderPorts); chains hanging from one port back on one
// line and terminal boxes placed on their hyperedge; and fans (findFan,
// restoreFanSymmetry).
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
// recentreNodesUnderPorts: every box under the middle of its ports, pushing
// its neighbours (with whatever is aligned to them) when it is blocked.
// ============================================================================

namespace hypergraph_logic {
    using namespace port_assignment_internal;

    // ── recentreNodesUnderPorts ──────────────────────────────────────────
    //
    // Step 1 (as before): ports stay where they are and every box moves
    // towards the middle of its own ports, as far as its neighbours in the
    // layer let it, in a left-right and a right-left sweep.
    //
    // Step 2 (pushing): a box still off its middle is blocked by its neighbour
    // on that side. Instead of giving up, it pushes that neighbour out of the
    // way, box and ports together, so the neighbour stays as centred as it
    // was. What gets pushed is a block: every node joined to the neighbour
    // through ports that are exactly aligned (a source and a target port of
    // one hyperedge on one vertical line), in any layer, since an alignment
    // only survives when both of its ports move by the same amount. A straight
    // dummy chain is such a block.
    //
    // A block that moves may run into other things, which it pushes in turn:
    //   - the next box of the layer, for each of its nodes (block separation);
    //   - the next port of the layer gap, for each of its ports, over the ports
    //     of both layers of the gap sorted by x: two ports never swap sides and
    //     never come closer than they are, or than 2 * MIN_VERTICAL_SEP if they
    //     are further apart. So the order of the vertical segments of every gap
    //     is kept, and with it every crossing, and no overlap is created.
    // Each of those leaves a slack (how far the block can move before it
    // touches), so a push of t moves a block at slack distance d from the
    // pushed one by max(0, t - d): the shortest slack path, found with
    // Dijkstra's algorithm over the blocks. The push is cut down to what the
    // least free block allows:
    //   - the pushing node's own block does not move (it is the box that moves
    //     under its ports);
    //   - no block is moved further than the block separation in all;
    //   - a dummy chain centred under its fork (resolveForkStem: at its middle
    //     or its median), and the nodes of that fork, stay where they are.
    // The sweeps are repeated a few times, as a push makes room for others.
    void GraphicalHypergraph::recentreNodesUnderPorts() {
        constexpr double EPS = 1e-6;
        const double block_sep = layout_settings_.block_sep;

        // ── Step 1: every box as far as its neighbours let it ─────────────
        for (const auto& [layer, data] : layers_) {
            const auto& nodes = data.nodes;
            int k = static_cast<int>(nodes.size());

            auto pass = [&](int start, int end, int step) {
                for (int i = start; i != end; i += step) {
                    Node* n = nodes[i].get();
                    NodeLayout& nl = node_layout_.at(n);

                    double min_p = std::numeric_limits<double>::max();
                    double max_p = std::numeric_limits<double>::lowest();
                    for (const Port& p : nl.source_ports) { min_p = std::min(min_p, p.x); max_p = std::max(max_p, p.x); }
                    for (const Port& p : nl.target_ports) { min_p = std::min(min_p, p.x); max_p = std::max(max_p, p.x); }
                    if (min_p > max_p) continue; // no ports at all: nothing to centre

                    double target = (min_p + max_p) * 0.5;
                    if (nl.x == target) continue;
                    double width_n = n->getWidth();

                    double low = std::numeric_limits<double>::lowest();
                    if (i > 0) {
                        Node* l = nodes[i - 1].get();
                        double width_l = l->getWidth();
                        low = node_layout_.at(l).x + (width_l + width_n) * 0.5 + block_sep;
                    }

                    double high = std::numeric_limits<double>::max();
                    if (i < k - 1) {
                        Node* r = nodes[i + 1].get();
                        double width_r = r->getWidth();
                        high = node_layout_.at(r).x - (width_n + width_r) * 0.5 - block_sep;
                    }

                    if (low <= high)
                        nl.x = std::clamp(target, low, high);
                    // else: siblings already at minimum spacing, no room to move safely.
                }
                };

            pass(0, k, 1);       // left  -> right
            pass(k - 1, -1, -1); // right -> left
        }

        // ── Step 2: blocks ────────────────────────────────────────────────
        std::vector<Node*> all;
        std::unordered_map<Node*, int> id;
        std::vector<std::pair<int, int>> place; // node -> (layer, index in it)
        for (const auto& [layer, data] : layers_)
            for (int i = 0; i < static_cast<int>(data.nodes.size()); ++i) {
                id[data.nodes[i].get()] = static_cast<int>(all.size());
                all.push_back(data.nodes[i].get());
                place.push_back({ layer, i });
            }
        const int n_nodes = static_cast<int>(all.size());

        std::vector<int> parent(n_nodes);
        for (int i = 0; i < n_nodes; ++i) parent[i] = i;
        auto find = [&](int v) {
            while (parent[v] != v) { parent[v] = parent[parent[v]]; v = parent[v]; }
            return v;
        };

        // The ports of every layer gap, of both of its layers, sorted by x.
        // This order never changes below.
        struct GapPort { Port* port; int node; };
        std::vector<std::vector<GapPort>> gaps;
        std::vector<std::vector<std::pair<int, int>>> ports_of(n_nodes); // node -> (gap, index in it)
        for (const auto& [layer, data] : layers_) {
            auto next = layers_.find(layer + 1);
            if (next == layers_.end()) continue;
            std::vector<GapPort> ports;
            for (const auto& n : data.nodes)
                for (Port& p : node_layout_.at(n.get()).source_ports) ports.push_back({ &p, id.at(n.get()) });
            for (const auto& n : next->second.nodes)
                for (Port& p : node_layout_.at(n.get()).target_ports) ports.push_back({ &p, id.at(n.get()) });
            if (ports.empty()) continue;
            std::stable_sort(ports.begin(), ports.end(),
                [](const GapPort& a, const GapPort& b) { return a.port->x < b.port->x; });

            // Aligned ports of one hyperedge join their nodes into one block.
            for (size_t i = 0; i < ports.size(); ++i)
                for (size_t j = i + 1; j < ports.size() && ports[j].port->x - ports[i].port->x < EPS; ++j)
                    if (ports[i].port->edge == ports[j].port->edge)
                        parent[find(ports[i].node)] = find(ports[j].node);

            const int g = static_cast<int>(gaps.size());
            for (int i = 0; i < static_cast<int>(ports.size()); ++i) ports_of[ports[i].node].push_back({ g, i });
            gaps.push_back(std::move(ports));
        }

        std::vector<std::vector<int>> members(n_nodes); // by block root
        for (int v = 0; v < n_nodes; ++v) members[find(v)].push_back(v);

        // Dummy chains centred under their fork stay, with the fork's two ends.
        std::vector<char> frozen(n_nodes, 0); // by block root
        for (int v = 0; v < n_nodes; ++v) {
            Node* d = all[v];
            if (!d->isDummy()) continue;
            const NodeLayout& dl = node_layout_.at(d);
            for (const bool top : { true, false }) {
                const auto& own = top ? dl.target_ports : dl.source_ports;
                if (own.empty()) continue;
                Hyperedge* edge = own.front().edge;
                const auto across = top ? edge->getSources() : edge->getTargets();
                const auto own_side = top ? edge->getTargets() : edge->getSources();
                if (own_side.size() != 1 || across.size() < 2) continue;
                std::vector<double> fork;
                for (const auto& a : across) {
                    const NodeLayout& al = node_layout_.at(a.get());
                    for (const Port& p : top ? al.source_ports : al.target_ports)
                        if (p.edge == edge) fork.push_back(p.x);
                }
                if (fork.size() < 2) continue;
                std::sort(fork.begin(), fork.end());
                const double mid = (fork.front() + fork.back()) * 0.5;
                const double median = (fork[(fork.size() - 1) / 2] + fork[fork.size() / 2]) * 0.5;
                const double x = own.front().x;
                if (std::abs(x - mid) > EPS && std::abs(x - median) > EPS) continue;
                frozen[find(v)] = 1;
                for (const auto& a : across) frozen[find(id.at(a.get()))] = 1;
            }
        }

        std::vector<double> moved(n_nodes, 0.0); // by block root: its displacement so far

        // Pushes the block of 'origin' by up to 'want' in direction s (-1 left,
        // +1 right), with whatever it runs into, never moving the block of
        // 'pusher'. Returns how far the block of 'origin' went.
        auto push = [&](int origin, int pusher, int s, double want) -> double {
            const int O = find(origin), F = find(pusher);
            if (O == F) return 0.0;

            std::unordered_map<int, double> dist; // block -> least slack from O
            using Item = std::pair<double, int>;
            std::priority_queue<Item, std::vector<Item>, std::greater<Item>> queue;
            dist[O] = 0.0;
            queue.push({ 0.0, O });
            double t = want;
            auto relax = [&](int block, double d) {
                auto it = dist.find(block);
                if (it != dist.end() && it->second <= d) return;
                dist[block] = d;
                queue.push({ d, block });
                };
            while (!queue.empty()) {
                const auto [d, B] = queue.top();
                queue.pop();
                if (d > dist.at(B)) continue;
                if (d >= t - EPS) break; // too far to be reached by this push

                const double cap = (B == F || frozen[B]) ? 0.0 : std::max(0.0, block_sep - s * moved[B]);
                t = std::min(t, d + cap);
                if (t <= EPS) return 0.0;

                for (int m : members[B]) {
                    // The next box of its layer.
                    const auto [layer, pos] = place[m];
                    const auto& nodes = layers_.at(layer).nodes;
                    const int j = pos + s;
                    if (j >= 0 && j < static_cast<int>(nodes.size())) {
                        const int u = id.at(nodes[j].get());
                        if (find(u) != B) {
                            const double gap = s * (node_layout_.at(all[u]).x - node_layout_.at(all[m]).x);
                            const double sep = neighbourSep(all[u], all[m], block_sep);
                            relax(find(u), d + std::max(0.0, gap - sep));
                        }
                    }
                    // The next port of each gap its ports are in.
                    for (const auto& [g, i] : ports_of[m]) {
                        const int q = i + s;
                        if (q < 0 || q >= static_cast<int>(gaps[g].size())) continue;
                        const GapPort& other = gaps[g][q];
                        if (find(other.node) == B) continue;
                        const double apart = std::abs(other.port->x - gaps[g][i].port->x);
                        relax(find(other.node), d + std::max(0.0, apart - 2 * MIN_VERTICAL_SEP));
                    }
                }
            }

            for (const auto& [B, d] : dist) {
                const double shift = t - d;
                if (shift <= EPS) continue;
                moved[B] += s * shift;
                for (int m : members[B]) {
                    NodeLayout& nl = node_layout_.at(all[m]);
                    nl.x += s * shift;
                    for (Port& p : nl.source_ports) p.x += s * shift;
                    for (Port& p : nl.target_ports) p.x += s * shift;
                }
            }
            return t;
            };

        // ── Step 2: boxes still off their middle push their neighbour ─────
        auto recentre = [&](int layer, int i) -> bool {
            const auto& nodes = layers_.at(layer).nodes;
            Node* n = nodes[i].get();
            if (n->isDummy()) return false;
            NodeLayout& nl = node_layout_.at(n);

            double min_p = std::numeric_limits<double>::max();
            double max_p = std::numeric_limits<double>::lowest();
            for (const Port& p : nl.source_ports) { min_p = std::min(min_p, p.x); max_p = std::max(max_p, p.x); }
            for (const Port& p : nl.target_ports) { min_p = std::min(min_p, p.x); max_p = std::max(max_p, p.x); }
            if (min_p > max_p) return false;

            const double off = (min_p + max_p) * 0.5 - nl.x;
            if (std::abs(off) < EPS) return false;
            const int s = off > 0 ? 1 : -1;
            const double want = std::abs(off);

            const int j = i + s;
            if (j < 0 || j >= static_cast<int>(nodes.size())) { nl.x += off; return true; }
            Node* nb = nodes[j].get();
            const double room = s * (node_layout_.at(nb).x - nl.x) - (nb->getWidth() + n->getWidth()) * 0.5 - block_sep;
            if (room < -EPS) return false; // already too close: nothing safe to do

            double move = std::min(want, std::max(0.0, room));
            if (move < want - EPS) move += push(id.at(nb), id.at(n), s, want - move);
            if (move < EPS) return false;
            nl.x += s * move;
            return true;
            };

        for (int round = 0; round < 3; ++round) {
            bool changed = false;
            for (const auto& [layer, data] : layers_) {
                const int k = static_cast<int>(data.nodes.size());
                for (int i = 0; i < k; ++i) changed |= recentre(layer, i);
                for (int i = k - 1; i >= 0; --i) changed |= recentre(layer, i);
            }
            if (!changed) break;
        }
    }

} // namespace hypergraph_logic

// ============================================================================
// straightenSingleLinkChains and centerSingleHyperedgeTerminalNodes: chains
// hanging from one port back on one line, terminal boxes placed on their
// hyperedge (paired with an end across, or centred on the other side).
// ============================================================================

namespace hypergraph_logic {
    using namespace port_assignment_internal;

    // ── straightenSingleLinkChains ───────────────────────────────────────
    //
    // Brandes-Köpf puts a node with a single neighbour right under (or over) it,
    // but once the ports are placed, recentreNodesUnderPorts centres every box
    // between its own ports, and a chain hanging from an off-centre port becomes a
    // staircase. This pass puts such chains back on one vertical line.
    //
    // A downward chain is a real head H with a single source port, followed by
    // nodes N2..Nk each joined to the previous one by a hyperedge with that one
    // source and that one target, every Ni having that single target port and,
    // but the last, a single source port; Nk is a leaf. Dummies may be among
    // N2..N(k-1). An upward chain is its mirror: a real tail with a single target
    // port, hanging from a root. The whole chain (anchor included) moves to one X,
    // the first of these that is feasible:
    //   1. the middle of the anchor's other ports (its target ports for a head,
    //      its source ports for a tail), so the anchor stays symmetric;
    //   2. the anchor's current x (its other ports are then not symmetric).
    // If neither is, nothing moves. X is feasible when every box of the chain fits
    // there with the block separation to its neighbours, the anchor's other ports stay on
    // its box, and, in every gap the chain crosses, its vertical line keeps
    // MIN_VERTICAL_SEP from every other port without sweeping past one, so no
    // crossing is added or removed.
    void GraphicalHypergraph::straightenSingleLinkChains() {
        // The single port of 'node' on the given side, if it has exactly one.
        auto onlyPort = [&](Node* node, bool source) -> Port* {
            auto& ports = source ? node_layout_.at(node).source_ports : node_layout_.at(node).target_ports;
            return ports.size() == 1 ? &ports.front() : nullptr;
        };
        // The node at the other end of a hyperedge with a single source and a single target.
        auto across = [](const Port* port, bool from_source) -> Node* {
            const auto sources = port->edge->getSources();
            const auto targets = port->edge->getTargets();
            if (sources.size() != 1 || targets.size() != 1) return nullptr;
            return (from_source ? targets : sources).front().get();
        };
        // Where the centre of 'node', in 'layer', may go.
        auto boxWindow = [&](int layer, Node* node) -> Interval {
            const auto& nodes = layers_.at(layer).nodes;
            const int k = static_cast<int>(nodes.size());
            const int i = static_cast<int>(std::find_if(nodes.begin(), nodes.end(),
                [node](const NodePtr& n) { return n.get() == node; }) - nodes.begin());
            double low = -std::numeric_limits<double>::infinity();
            double high = std::numeric_limits<double>::infinity();
            if (i > 0) {
                Node* l = nodes[i - 1].get();
                low = node_layout_.at(l).x + neighbourSep(l, node, layout_settings_.block_sep);
            }
            if (i < k - 1) {
                Node* r = nodes[i + 1].get();
                high = node_layout_.at(r).x - neighbourSep(r, node, layout_settings_.block_sep);
            }
            return { low, high };
        };

        // The chain from 'anchor' (top to bottom when downward), or empty if there is none.
        auto chainFrom = [&](Node* anchor, bool downward) {
            std::vector<Node*> chain;
            if (anchor->isDummy()) return chain;
            Port* link = onlyPort(anchor, downward);
            if (!link) return chain;
            chain.push_back(anchor);
            Node* current = anchor;
            while (true) {
                Node* next = across(link, downward);
                if (!next || onlyPort(next, !downward) == nullptr) return std::vector<Node*>{};
                chain.push_back(next);
                current = next;
                auto& onward = downward ? node_layout_.at(current).source_ports : node_layout_.at(current).target_ports;
                if (onward.empty()) break; // the leaf (or the root) closes the chain
                link = onlyPort(current, downward);
                if (!link) return std::vector<Node*>{};
            }
            if (!downward) std::reverse(chain.begin(), chain.end());
            return chain;
        };

        auto feasible = [&](const std::vector<Node*>& chain, Node* anchor, bool downward, double X) {
            for (Node* node : chain) {
                const Interval w = boxWindow(node->getLayer(), node);
                if (X < w.first || X > w.second) return false;
            }
            // The anchor's other ports stay where they are, so they must still be on its box.
            const double half = anchor->getWidth() * 0.5;
            for (const Port& p : downward ? node_layout_.at(anchor).target_ports : node_layout_.at(anchor).source_ports)
                if (p.x < X - half || p.x > X + half) return false;

            for (size_t i = 0; i + 1 < chain.size(); ++i) {
                Node* upper = chain[i];
                Node* lower = chain[i + 1];
                const Port& a = node_layout_.at(upper).source_ports.front();
                const Port& b = node_layout_.at(lower).target_ports.front();
                auto blocks = [&](const Port& q) {
                    if (q.edge == a.edge) return false;
                    if (std::abs(q.x - X) < MIN_VERTICAL_SEP) return true;
                    auto strictlyBetween = [&](double from) { return std::min(from, X) < q.x && q.x < std::max(from, X); };
                    return strictlyBetween(a.x) || strictlyBetween(b.x);
                };
                for (const auto& n : layers_.at(upper->getLayer()).nodes)
                    for (const Port& q : node_layout_.at(n.get()).source_ports) if (blocks(q)) return false;
                for (const auto& n : layers_.at(lower->getLayer()).nodes)
                    for (const Port& q : node_layout_.at(n.get()).target_ports) if (blocks(q)) return false;
            }
            return true;
        };

        auto straighten = [&](Node* anchor, bool downward) {
            const std::vector<Node*> chain = chainFrom(anchor, downward);
            if (chain.empty()) return;

            std::vector<double> candidates;
            const auto& others = downward ? node_layout_.at(anchor).target_ports : node_layout_.at(anchor).source_ports;
            if (!others.empty()) {
                auto [lo, hi] = std::minmax_element(others.begin(), others.end(),
                    [](const Port& p, const Port& q) { return p.x < q.x; });
                candidates.push_back((lo->x + hi->x) * 0.5);
            }
            candidates.push_back(node_layout_.at(anchor).x);

            for (double X : candidates) {
                if (!feasible(chain, anchor, downward, X)) continue;
                for (Node* node : chain) {
                    NodeLayout& nl = node_layout_.at(node);
                    nl.x = X;
                    for (Port& p : nl.source_ports) if (node != anchor || downward) p.x = X;
                    for (Port& p : nl.target_ports) if (node != anchor || !downward) p.x = X;
                }
                return;
            }
        };

        // Downward chains, layer by layer from the top, then upward ones from the
        // bottom; within a layer, left to right and back, since a move can make
        // room for a neighbour's.
        for (auto it = layers_.begin(); it != layers_.end(); ++it) {
            const auto nodes = it->second.nodes;
            for (const auto& n : nodes) straighten(n.get(), true);
            for (auto r = nodes.rbegin(); r != nodes.rend(); ++r) straighten(r->get(), true);
        }
        for (auto it = layers_.rbegin(); it != layers_.rend(); ++it) {
            const auto nodes = it->second.nodes;
            for (const auto& n : nodes) straighten(n.get(), false);
            for (auto r = nodes.rbegin(); r != nodes.rend(); ++r) straighten(r->get(), false);
        }
    }

    // ── centerSingleHyperedgeTerminalNodes ───────────────────────────────
    //
    // Terminal boxes are boxes with a single port in all: a root whose only line
    // goes down, or a leaf whose only line comes up. Only they move here, and
    // each hyperedge decides where its terminal ends stand, from its ends in the
    // gap (its source ports above, its target ports below):
    //   - ends already lined up across (an upper and a lower port at one x) are
    //     done and set aside;
    //   - with as many unaligned ends above as below, they pair in order, left
    //     to right, and the terminal end of each pair moves under (or over) its
    //     partner. When both are terminal, the leaf moves under its parent, or
    //     the root over its child if the leaf cannot;
    //   - otherwise the side with fewer ends (k of n) stands centred on the other
    //     side's ends, as Brandes-Köpf draws it: with n - k even, under the k
    //     middle ends; with n - k odd, at the k middle midpoints between
    //     neighbouring ends. So 3 -> 1 goes under the middle source, 3 -> 2
    //     between the sources, 4 -> 2 under the two middle ones. Each terminal
    //     end takes the slot of its rank.
    // A terminal box moves only within the room its layer neighbours leave, not
    // within 2*MIN_VERTICAL_SEP of a vertical line its own would run into (one
    // sharing heights with it), and not within MIN_VERTICAL_SEP of any other port
    // across (one lying above or below it: on one x the two would read as one
    // line). When its slot cannot be reached, it lines up with the end across
    // closest to the slot, if one can be reached; otherwise it stays where it is.
    void GraphicalHypergraph::centerSingleHyperedgeTerminalNodes(std::vector<port_assignment_internal::PortAssigner*>& assigners) {
        using namespace port_assignment_internal;
        constexpr double INF = std::numeric_limits<double>::infinity();
        constexpr double EPS = 1e-6;
        const double block_sep = layout_settings_.block_sep;

        auto terminal = [&](Node* n) {
            if (n->isDummy()) return false;
            const NodeLayout& nl = node_layout_.at(n);
            return nl.source_ports.size() + nl.target_ports.size() == 1;
        };

        // One end of a hyperedge in a gap: its box and its port there.
        struct End { Node* node; Port* port; bool terminal; };

        // Where the terminal box of `end` may stand: an upper end (a root) runs
        // its line down to the bar of `edge`, a lower end (a leaf) up from it.
        auto allowedFor = [&](const End& end, bool upper, Hyperedge* edge, int gap, PortAssigner* assigner) {
            const auto& nodes = layers_.at(end.node->getLayer()).nodes;
            const int k = static_cast<int>(nodes.size());
            const int i = static_cast<int>(std::find_if(nodes.begin(), nodes.end(),
                [&](const NodePtr& n) { return n.get() == end.node; }) - nodes.begin());
            const double low = i > 0 ? node_layout_.at(nodes[i - 1].get()).x + neighbourSep(nodes[i - 1].get(), end.node, block_sep) : -INF;
            const double high = i + 1 < k ? node_layout_.at(nodes[i + 1].get()).x - neighbourSep(nodes[i + 1].get(), end.node, block_sep) : INF;
            if (low > high) return std::vector<Interval>{};

            std::vector<Interval> zones;
            for (const auto& f : layers_.at(gap).outgoing_edges) {
                if (f.get() == edge) continue;
                // A root's line goes down past the lines that come down from the bars
                // above its own; a leaf's comes up past those that go down to the bars
                // below it. Any other port across lies above or below it.
                const bool shares = upper ? assigner->edgeOrderedBefore(f.get(), edge) : assigner->edgeOrderedBefore(edge, f.get());
                const double r = shares ? 2 * MIN_VERTICAL_SEP : MIN_VERTICAL_SEP;
                for (const auto& other : upper ? f->getTargets() : f->getSources()) {
                    const NodeLayout& ol = node_layout_.at(other.get());
                    for (const Port& p : upper ? ol.target_ports : ol.source_ports)
                        if (p.edge == f.get() && low < p.x + r && p.x - r < high) zones.push_back({ p.x - r, p.x + r });
                }
            }
            return subtractRegions({ low, high }, zones);
        };

        // Moves the box of `end` (and its single port) to x, if it may stand there.
        auto moveTo = [&](End& end, bool upper, double x, Hyperedge* edge, int gap, PortAssigner* assigner) {
            if (std::abs(end.port->x - x) < EPS) return true;
            if (!insideAny(allowedFor(end, upper, edge, gap, assigner), x)) return false;
            node_layout_.at(end.node).x = x;
            end.port->x = x;
            return true;
        };

        // Twice over, since a move can make room for another one.
        for (int round = 0; round < 2; ++round) {
            for (const auto& [layer, data] : layers_) {
                if (!layers_.count(layer + 1) || layer >= static_cast<int>(assigners.size()) || !assigners[layer]) continue;
                PortAssigner* assigner = assigners[layer];

                for (const auto& edge_ptr : data.outgoing_edges) {
                    Hyperedge* edge = edge_ptr.get();
                    std::vector<End> ups, downs;
                    for (const auto& s : edge->getSources())
                        for (Port& p : node_layout_.at(s.get()).source_ports)
                            if (p.edge == edge) ups.push_back({ s.get(), &p, terminal(s.get()) });
                    for (const auto& t : edge->getTargets())
                        for (Port& p : node_layout_.at(t.get()).target_ports)
                            if (p.edge == edge) downs.push_back({ t.get(), &p, terminal(t.get()) });
                    const auto isTerminal = [](const End& e) { return e.terminal; };
                    if (std::none_of(ups.begin(), ups.end(), isTerminal) && std::none_of(downs.begin(), downs.end(), isTerminal))
                        continue;
                    const auto byX = [](const End& a, const End& b) { return a.port->x < b.port->x; };
                    std::sort(ups.begin(), ups.end(), byX);
                    std::sort(downs.begin(), downs.end(), byX);

                    // The ends already lined up across are done.
                    std::vector<char> up_done(ups.size(), 0), down_done(downs.size(), 0);
                    for (size_t i = 0; i < ups.size(); ++i)
                        for (size_t j = 0; j < downs.size(); ++j)
                            if (!up_done[i] && !down_done[j] && std::abs(ups[i].port->x - downs[j].port->x) < EPS)
                                up_done[i] = down_done[j] = 1;
                    std::vector<End> U, D;
                    for (size_t i = 0; i < ups.size(); ++i) if (!up_done[i]) U.push_back(ups[i]);
                    for (size_t j = 0; j < downs.size(); ++j) if (!down_done[j]) D.push_back(downs[j]);
                    if (U.empty() || D.empty()) continue;

                    if (U.size() == D.size()) {
                        // Paired in order: the leaf under its parent, else the root over its child.
                        for (size_t i = 0; i < U.size(); ++i) {
                            if (std::abs(U[i].port->x - D[i].port->x) < EPS) continue;
                            const double up_x = U[i].port->x, down_x = D[i].port->x;
                            if (D[i].terminal && moveTo(D[i], false, up_x, edge, layer, assigner)) continue;
                            if (U[i].terminal) moveTo(U[i], true, down_x, edge, layer, assigner);
                        }
                        continue;
                    }

                    // The side with fewer ends, centred on the other side's ends.
                    const bool small_up = U.size() < D.size();
                    std::vector<End>& small = small_up ? U : D;
                    const std::vector<End>& large = small_up ? D : U;
                    const size_t k = small.size(), n = large.size();
                    std::vector<double> slots(k);
                    if ((n - k) % 2 == 0) {
                        const size_t start = (n - k) / 2;
                        for (size_t i = 0; i < k; ++i) slots[i] = large[start + i].port->x;
                    }
                    else {
                        const size_t start = (n - 1 - k) / 2;
                        for (size_t i = 0; i < k; ++i)
                            slots[i] = (large[start + i].port->x + large[start + i + 1].port->x) * 0.5;
                    }
                    for (size_t i = 0; i < k; ++i) {
                        if (!small[i].terminal) continue;
                        if (moveTo(small[i], small_up, slots[i], edge, layer, assigner)) continue;
                        // The slot cannot be reached: lined up with the end across
                        // closest to it, if one can be.
                        std::vector<double> across;
                        for (const End& e : large) across.push_back(e.port->x);
                        std::sort(across.begin(), across.end(), [&](double a, double b) {
                            return std::abs(a - slots[i]) < std::abs(b - slots[i]);
                        });
                        for (double x : across)
                            if (moveTo(small[i], small_up, x, edge, layer, assigner)) break;
                    }
                }
            }
        }
    }

} // namespace hypergraph_logic

// ============================================================================
// Fans: a box side whose lines each go, one to one, to a different node
// across the gap, with the box between them (findFan). restoreFanSymmetry
// repairs a fan aligned on one side only and centres fan boxes.
// ============================================================================

namespace port_assignment_internal {

    using namespace hypergraph_logic;

    // ── Fans ──────────────────────────────────────────────────────────────────────
    //
    // A fan is a side of a real box (its source ports when 'bottom', its target
    // ports otherwise) with two or more ports, each the single source (or the
    // single target) of a one-to-one hyperedge leading to a different node
    // across the gap. Those nodes must visibly belong to the box: consecutive
    // in their layer ('partner_layer'), with the box's centre within the span
    // of their centres, so that the fan opens on both sides of it (a box out
    // at one end of its partners draws an L, not a mirror image, however
    // close they are).
    //
    // A fan conflicts with any other box side of its layer fanning out the
    // same way (two or more such lines to consecutive nodes, wherever that box
    // stands) whose span of partner centres overlaps its own: both symmetries
    // cannot hold at once (a ladder: a and x over b and y), so it is no fan,
    // and its lines are left to the ordinary rules. Spans that only touch
    // (sharing their end partner, as a zigzag a -> {c, d}, b -> {d, e}) do not
    // conflict.
    //
    // Brandes-Köpf draws a fan as a mirror image. Lining up only some of its
    // lines makes it lopsided, so with its lines numbered 0..k-1 from the left,
    // lines i and k-1-i are both aligned or neither (the middle line of an odd
    // fan is free). The integer model then takes whatever the finished greedy
    // left aligned as allowed, and may not add a lopsided alignment itself
    // (collectFans).
    // held: the partner is shared, held by a line from another box that is not
    // a fan itself (its own position is that box's to decide, not this fan's
    // to mirror). A mirrored pair with a held line may then be aligned on one
    // side only; with neither line aligned, the fan's symmetry still applies.

    // The fan of one box side, ignoring other fans; its span in lo_x / hi_x.
    // With 'require_inside' false, a box outside its partners' span counts
    // too: it could still be moved over them, so its lines compete for the
    // same room (findFan compares against those).
    bool fanCandidate(Node* box, bool bottom, const LayerData& partner_layer,
        std::unordered_map<Node*, NodeLayout>& node_layout, std::vector<FanLine>& fan, double& lo_x, double& hi_x,
        bool require_inside)
    {
        fan.clear();
        if (box->isDummy()) return false;
        auto& own = bottom ? node_layout.at(box).source_ports : node_layout.at(box).target_ports;
        if (own.size() < 2) return false;

        std::unordered_set<Node*> seen;
        int lo_pos = INT_MAX, hi_pos = INT_MIN;
        lo_x = std::numeric_limits<double>::max();
        hi_x = std::numeric_limits<double>::lowest();
        for (Port& p : own) {
            Hyperedge* e = p.edge;
            if (e->getSources().size() != 1 || e->getTargets().size() != 1) return false;
            Node* partner = (bottom ? e->getTargets() : e->getSources()).front().get();
            if (!seen.insert(partner).second) return false;
            auto& partner_ports = bottom ? node_layout.at(partner).target_ports : node_layout.at(partner).source_ports;
            Port* across = nullptr;
            for (Port& q : partner_ports) if (q.edge == e) across = &q;
            if (!across) return false;
            const auto& nodes = partner_layer.nodes;
            const int pos = static_cast<int>(std::find_if(nodes.begin(), nodes.end(),
                [partner](const NodePtr& n) { return n.get() == partner; }) - nodes.begin());
            if (pos >= static_cast<int>(nodes.size())) return false;
            lo_pos = std::min(lo_pos, pos);
            hi_pos = std::max(hi_pos, pos);
            const double px = node_layout.at(partner).x;
            lo_x = std::min(lo_x, px);
            hi_x = std::max(hi_x, px);
            fan.push_back({ &p, partner, across });
        }
        const int k = static_cast<int>(fan.size());
        if (hi_pos - lo_pos + 1 != k) { fan.clear(); return false; }
        const double x = node_layout.at(box).x;
        if (require_inside && (x < lo_x - 1e-6 || x > hi_x + 1e-6)) { fan.clear(); return false; }
        return true;
    }

    // The fan of one box side ('box_layer' is the box's own layer), or false
    // when it is none or conflicts with another fan of that layer facing the
    // same way: their spans overlap and they share two or more partners (a
    // ladder: a and x both over b and y). Sharing one partner (a zigzag, or
    // a -> {c, d} next to b -> {c, e}) is no conflict.
    bool findFan(Node* box, bool bottom, const LayerData& box_layer, const LayerData& partner_layer,
        std::unordered_map<Node*, NodeLayout>& node_layout, double block_sep, std::vector<FanLine>& fan)
    {
        double lo, hi;
        if (!fanCandidate(box, bottom, partner_layer, node_layout, fan, lo, hi)) return false;
        std::vector<FanLine> other;
        for (const auto& n : box_layer.nodes) {
            if (n.get() == box) continue;
            double olo, ohi;
            if (!fanCandidate(n.get(), bottom, partner_layer, node_layout, other, olo, ohi, false)) continue;
            if (!(lo < ohi - 1e-6 && olo < hi - 1e-6)) continue;
            int shared = 0;
            for (const FanLine& a : fan)
                for (const FanLine& b : other) shared += a.partner == b.partner;
            if (shared >= 2) { fan.clear(); return false; }
        }

        // Which partners are held: another line reaches them, from a box that
        // is not a fan itself, and they could be lined up with it (its port
        // within one block separation, plus half of each box's width, of the
        // partner's).
        for (FanLine& line : fan) {
            const auto& partner_ports = bottom ? node_layout.at(line.partner).target_ports : node_layout.at(line.partner).source_ports;
            for (const Port& q : partner_ports) {
                if (&q == line.across) continue;
                for (const auto& n : bottom ? q.edge->getSources() : q.edge->getTargets()) {
                    if (n.get() == box) continue;
                    double olo, ohi;
                    if (fanCandidate(n.get(), bottom, partner_layer, node_layout, other, olo, ohi)) continue;
                    const auto& n_ports = bottom ? node_layout.at(n.get()).source_ports : node_layout.at(n.get()).target_ports;
                    for (const Port& s : n_ports) {
                        if (s.edge != q.edge) continue;
                        const double reach = block_sep + (n->getWidth() + line.partner->getWidth()) * 0.5;
                        if (std::abs(s.x - q.x) <= reach) line.held = true;
                    }
                }
            }
        }
        return true;
    }

    // A mirrored pair of a fan that may be aligned on one side only.
    bool fanPairFree(const FanLine& a, const FanLine& b) { return a.held || b.held; }

    bool fanLineAligned(const FanLine& line) { return std::abs(line.own->x - line.across->x) < 1e-6; }

} // namespace port_assignment_internal

namespace hypergraph_logic {
    using namespace port_assignment_internal;

    // ── restoreFanSymmetry ───────────────────────────────────────────────
    void GraphicalHypergraph::restoreFanSymmetry() {
        using namespace port_assignment_internal;
        constexpr double EPS = 1e-6;
        const double block_sep = layout_settings_.block_sep;

        // The nodes that move with 'partner' when its port 'across' moves:
        // a whole straight dummy chain, or a box whose only port is 'across'.
        // Empty when it cannot move on its own.
        auto unitOf = [&](Node* partner, const Port* across) {
            std::vector<Node*> unit;
            if (!partner->isDummy()) {
                const NodeLayout& l = node_layout_.at(partner);
                if (l.source_ports.size() + l.target_ports.size() == 1) unit.push_back(partner);
                return unit;
            }
            auto linked = [](Node* a, Node* b) {
                if (!a->isDummy() || !b->isDummy()) return false;
                auto ch = a->getChildren();
                auto pa = b->getParents();
                return ch.size() == 1 && ch[0].get() == b && pa.size() == 1 && pa[0].get() == a;
            };
            Node* top = partner;
            while (true) {
                auto parents = top->getParents();
                if (parents.size() != 1 || !linked(parents[0].get(), top)) break;
                top = parents[0].get();
            }
            for (Node* m = top;;) {
                unit.push_back(m);
                auto children = m->getChildren();
                if (children.size() != 1 || !linked(m, children[0].get())) break;
                m = children[0].get();
            }
            const double x = across->x;
            for (Node* m : unit) {
                const NodeLayout& l = node_layout_.at(m);
                bool straight = std::abs(l.x - x) < EPS;
                for (const Port& p : l.source_ports) straight = straight && std::abs(p.x - x) < EPS;
                for (const Port& p : l.target_ports) straight = straight && std::abs(p.x - x) < EPS;
                if (!straight) return std::vector<Node*>{};
            }
            return unit;
        };

        // Moves the unit of 'partner' so that 'across' lands on X, if every
        // box of the unit keeps the block separation to its neighbours and,
        // in every gap its ports are in, no port passes another one or comes
        // closer than MIN_VERTICAL_SEP to one (ports of the same hyperedge
        // apart). Returns whether it moved.
        auto slide = [&](Node* partner, Port* across, double X) {
            const std::vector<Node*> unit = unitOf(partner, across);
            if (unit.empty()) return false;
            const double delta = X - across->x;
            if (std::abs(delta) < EPS) return true;
            const std::unordered_set<Node*> in_unit(unit.begin(), unit.end());

            for (Node* m : unit) {
                const auto& nodes = layers_.at(m->getLayer()).nodes;
                const int i = static_cast<int>(std::find_if(nodes.begin(), nodes.end(),
                    [m](const NodePtr& n) { return n.get() == m; }) - nodes.begin());
                const double nx = node_layout_.at(m).x + delta;
                if (i > 0) {
                    Node* l = nodes[i - 1].get();
                    if (nx < node_layout_.at(l).x + neighbourSep(l, m, block_sep) - EPS) return false;
                }
                if (i + 1 < static_cast<int>(nodes.size())) {
                    Node* r = nodes[i + 1].get();
                    if (nx > node_layout_.at(r).x - neighbourSep(r, m, block_sep) + EPS) return false;
                }

                const NodeLayout& ml = node_layout_.at(m);
                for (const bool source : { true, false }) {
                    // The gap of this side: the source ports of its upper layer
                    // and the target ports of its lower one.
                    const int upper = source ? m->getLayer() : m->getLayer() - 1;
                    if (!layers_.count(upper) || !layers_.count(upper + 1)) continue;
                    for (const Port& p : source ? ml.source_ports : ml.target_ports) {
                        const double from = p.x, to = p.x + delta;
                        auto blocks = [&](Node* n, const Port& q) {
                            if (in_unit.count(n) || q.edge == p.edge) return false;
                            if (std::abs(q.x - to) < MIN_VERTICAL_SEP) return true;
                            return std::min(from, to) < q.x && q.x < std::max(from, to);
                        };
                        for (const auto& n : layers_.at(upper).nodes)
                            for (const Port& q : node_layout_.at(n.get()).source_ports) if (blocks(n.get(), q)) return false;
                        for (const auto& n : layers_.at(upper + 1).nodes)
                            for (const Port& q : node_layout_.at(n.get()).target_ports) if (blocks(n.get(), q)) return false;
                    }
                }
            }

            for (Node* m : unit) {
                NodeLayout& l = node_layout_.at(m);
                l.x += delta;
                for (Port& p : l.source_ports) p.x += delta;
                for (Port& p : l.target_ports) p.x += delta;
            }
            return true;
        };

        std::vector<FanLine> fan;
        for (const auto& [layer, data] : layers_) {
            for (const auto& node : data.nodes) {
                for (const bool bottom : { true, false }) {
                    auto partner_layer = layers_.find(bottom ? layer + 1 : layer - 1);
                    if (partner_layer == layers_.end()) continue;
                    if (!findFan(node.get(), bottom, data, partner_layer->second, node_layout_, block_sep, fan)) continue;
                    const int k = static_cast<int>(fan.size());
                    for (int i = 0; i < k / 2; ++i) {
                        const int j = k - 1 - i;
                        const bool ai = fanLineAligned(fan[i]), aj = fanLineAligned(fan[j]);
                        if (ai == aj) continue;
                        if (fanPairFree(fan[i], fan[j])) continue; // aligned on one side: allowed
                        const FanLine& on = ai ? fan[i] : fan[j];   // the aligned line
                        const FanLine& off = ai ? fan[j] : fan[i];  // its mirror, not aligned
                        // First: align the other one too.
                        if (slide(off.partner, off.across, off.own->x)) continue;
                        // Otherwise: the aligned one to the mirror image of the other's jog.
                        slide(on.partner, on.across, on.own->x - (off.across->x - off.own->x));
                    }
                }
            }
        }

        // ── Centre every fan's box over its partners ──────────────────────
        //
        // A fan none of whose lines is aligned draws its jogs as mirror images
        // only when its box stands over the middle of its partners: for lines
        // i and k-1-i, own_i + own_j = across_i + across_j. The box (with all
        // its ports) is moved towards that, as far as it can go:
        //   - only a box with no aligned port on either side (a move would
        //     break that alignment);
        //   - keeping the block separation to its neighbours in its layer;
        //   - in every gap its ports are in, no port passing another one or
        //     coming closer than MIN_VERTICAL_SEP to it (nor closer than it
        //     already is), so no crossing changes.
        // When it cannot move at all, the drawing stays as it was.
        auto isAligned = [&](Node* n, const Port& p, bool source) {
            auto ends = source ? p.edge->getTargets() : p.edge->getSources();
            for (const auto& other : ends) {
                const NodeLayout& ol = node_layout_.at(other.get());
                for (const Port& q : source ? ol.target_ports : ol.source_ports)
                    if (q.edge == p.edge && std::abs(q.x - p.x) < EPS) return true;
            }
            (void)n;
            return false;
        };

        for (const auto& [layer, data] : layers_) {
            const auto& nodes = data.nodes;
            for (int idx = 0; idx < static_cast<int>(nodes.size()); ++idx) {
                Node* box = nodes[idx].get();
                if (box->isDummy()) continue;
                NodeLayout& bl = node_layout_.at(box);

                bool any_aligned = false;
                for (const Port& p : bl.source_ports) any_aligned = any_aligned || isAligned(box, p, true);
                for (const Port& p : bl.target_ports) any_aligned = any_aligned || isAligned(box, p, false);
                if (any_aligned) continue;

                // How far the box should move: the mean, over its fans' mirrored
                // pairs, of what centres each pair.
                double want = 0.0;
                int pairs = 0;
                for (const bool bottom : { true, false }) {
                    auto partner_layer = layers_.find(bottom ? layer + 1 : layer - 1);
                    if (partner_layer == layers_.end()) continue;
                    if (!findFan(box, bottom, data, partner_layer->second, node_layout_, block_sep, fan)) continue;
                    const int k = static_cast<int>(fan.size());
                    for (int i = 0; i < k / 2; ++i) {
                        const int j = k - 1 - i;
                        want += ((fan[i].across->x + fan[j].across->x) - (fan[i].own->x + fan[j].own->x)) * 0.5;
                        ++pairs;
                    }
                }
                if (pairs == 0) continue;
                want /= pairs;
                if (std::abs(want) < EPS) continue;

                // How far it can move.
                double lo = -std::numeric_limits<double>::infinity(), hi = std::numeric_limits<double>::infinity();
                if (idx > 0) {
                    Node* l = nodes[idx - 1].get();
                    lo = std::max(lo, std::min(0.0, node_layout_.at(l).x + (l->getWidth() + box->getWidth()) * 0.5 + block_sep - bl.x));
                }
                if (idx + 1 < static_cast<int>(nodes.size())) {
                    Node* r = nodes[idx + 1].get();
                    hi = std::min(hi, std::max(0.0, node_layout_.at(r).x - (r->getWidth() + box->getWidth()) * 0.5 - block_sep - bl.x));
                }
                for (const bool source : { true, false }) {
                    const int upper = source ? layer : layer - 1;
                    if (!layers_.count(upper) || !layers_.count(upper + 1)) continue;
                    for (const Port& p : source ? bl.source_ports : bl.target_ports) {
                        auto bound = [&](Node* n, const Port& q) {
                            if (n == box || q.edge == p.edge) return;
                            if (q.x <= p.x) lo = std::max(lo, std::min(0.0, q.x + MIN_VERTICAL_SEP - p.x));
                            else            hi = std::min(hi, std::max(0.0, q.x - MIN_VERTICAL_SEP - p.x));
                        };
                        for (const auto& n : layers_.at(upper).nodes)
                            for (const Port& q : node_layout_.at(n.get()).source_ports) bound(n.get(), q);
                        for (const auto& n : layers_.at(upper + 1).nodes)
                            for (const Port& q : node_layout_.at(n.get()).target_ports) bound(n.get(), q);
                    }
                }
                const double delta = std::clamp(want, lo, hi);
                if (std::abs(delta) < EPS) continue;
                bl.x += delta;
                for (Port& p : bl.source_ports) p.x += delta;
                for (Port& p : bl.target_ports) p.x += delta;
            }
        }
    }

} // namespace hypergraph_logic

// ============================================================================
// GraphicalHypergraph::keepPortsApart
//
// The new places of a side's ports are chosen together, by dynamic programming
// from left to right over a grid of its width (and the places the ports had):
// best[c] is the least cost of the ports so far with the last one at place c,
// which needs only the best of the port before at least the spacing to its left.
// A port costs the square of its move, more if it was straight above or below
// its line's other end, and far more on top of another line's segment.
// ============================================================================
namespace hypergraph_logic {

    void GraphicalHypergraph::keepPortsApart() {
        constexpr double EPS = 1e-9;
        constexpr double STEP = 0.5;       // of the grid of places
        constexpr double BENDS = 100.0;    // moving a port off a straight line, as 10 px
        constexpr double COVERS = 1e6;     // standing on another line
        constexpr double INF = std::numeric_limits<double>::infinity();

        for (const auto& [layer, data] : layers_) {
            for (const auto& node : data.nodes) {
                if (node->isDummy()) continue;
                NodeLayout& nl = node_layout_.at(node.get());
                for (const bool source : { true, false }) {
                    std::vector<Port>& ports = source ? nl.source_ports : nl.target_ports;
                    const int k = static_cast<int>(ports.size());
                    const double even = node->getWidth() / (k + 1);
                    const double least = std::min(MIN_PORT_SPACING, even);
                    bool tight = false;
                    for (int i = 1; i < k; ++i) tight = tight || ports[i].x - ports[i - 1].x < least - EPS;
                    if (!tight) continue;

                    // The lines of the gap, from the top bar down, and the ports
                    // across it: a line from above and one from below share
                    // heights when the first one's bar is the lower.
                    const auto upper = layers_.find(source ? layer : layer - 1);
                    const auto across = layers_.find(source ? layer + 1 : layer - 1);
                    if (upper == layers_.end() || across == layers_.end()) continue;
                    std::unordered_map<Hyperedge*, int> order;
                    for (const auto& e : upper->second.outgoing_edges) order.emplace(e.get(), static_cast<int>(order.size()));
                    std::vector<std::pair<double, Hyperedge*>> others;
                    for (const auto& n : across->second.nodes) {
                        const NodeLayout& other = node_layout_.at(n.get());
                        for (const Port& q : source ? other.target_ports : other.source_ports)
                            if (std::abs(q.x - nl.x) < node->getWidth()) others.emplace_back(q.x, q.edge);
                    }

                    // The places, off the corners by half the even spacing.
                    const double lo = nl.x - node->getWidth() / 2.0 + even / 2.0;
                    const double hi = nl.x + node->getWidth() / 2.0 - even / 2.0;
                    std::vector<double> places;
                    for (int j = 0; lo + j * STEP <= hi + EPS; ++j) places.push_back(lo + j * STEP);
                    for (const Port& p : ports)
                        if (p.x >= lo && p.x <= hi) places.push_back(p.x);
                    std::sort(places.begin(), places.end());
                    const int m = static_cast<int>(places.size());

                    std::vector<double> best(m, 0.0), next(m);
                    std::vector<std::vector<int>> from(k, std::vector<int>(m, -1));
                    for (int i = 0; i < k; ++i) {
                        const Port& p = ports[i];
                        bool straight = false;
                        std::vector<double> taken;
                        for (const auto& [x, edge] : others) {
                            if (edge == p.edge) straight = straight || std::abs(x - p.x) < 1e-6;
                            else if (source ? order[p.edge] > order[edge] : order[p.edge] < order[edge]) taken.push_back(x);
                        }
                        int reach = -1; // the best place of the port before that is far enough
                        for (int c = 0, b = 0; c < m; ++c) {
                            if (i > 0) {
                                for (; b < m && places[b] <= places[c] - least + EPS; ++b)
                                    if (best[b] < INF && (reach < 0 || best[b] < best[reach])) reach = b;
                                if (reach < 0) { next[c] = INF; continue; }
                                from[i][c] = reach;
                            }
                            const double move = places[c] - p.x;
                            double cost = move * move;
                            if (straight && std::abs(move) > 1e-6) cost += BENDS;
                            for (const double x : taken)
                                if (std::abs(x - places[c]) < MIN_PORT_SPACING / 2.0) cost += COVERS;
                            next[c] = (i > 0 ? best[reach] : 0.0) + cost;
                        }
                        best.swap(next);
                    }
                    int c = static_cast<int>(std::min_element(best.begin(), best.end()) - best.begin());
                    if (best[c] == INF) continue; // no room (cannot be: see widenBoxesForTheirLines)
                    for (int i = k - 1; i >= 0; --i) {
                        ports[i].x = places[c];
                        c = from[i][c];
                    }
                }
            }
        }
    }

} // namespace hypergraph_logic
